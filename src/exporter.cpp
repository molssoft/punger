#include "exporter.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <chrono>
#include <system_error>

#include "c_code.h"
#include "console.h"
#include "lifter.h"

namespace exporter {

namespace {

std::string hex8(std::uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%08X", v);
    return buf;
}

}  // namespace

Render irRenderer() {
    return [](const ir::Function& fn, const ir::Namer& namer) { return ir::toString(fn, namer); };
}

Render cRenderer() {
    return [](const ir::Function& fn, const ir::Namer& namer) { return ccode::toString(ccode::build(fn, namer)); };
}

void prepare(const std::filesystem::path& file, const PeInfo* pe, Analysis& analysis,
             std::unique_ptr<Disassembly>& disassembly) {
    disassembly.reset();
    analysis = Analysis();
    const auto sidecar = Analysis::sidecarPath(file);
    std::string error;
    bool fresh = false;
    if (auto saved = Analysis::load(sidecar, error); saved && saved->matches(file)) {
        analysis = std::move(*saved);
    } else if (pe) {
        analysis.seedFromPe(*pe);
        analysis.bindTo(file);
        fresh = true;
    }
    if (pe) {
        disassembly = std::make_unique<Disassembly>(analysis, *pe, file);
        const auto found = disassembly->discover();
        if (fresh || found.newFunctions + found.prologueFunctions + found.pointerFunctions > 0) analysis.save(sidecar);
    }
}

Result exportFunctions(const PeInfo& pe, const Analysis& analysis, const Disassembly& disassembly,
                       const std::filesystem::path& dir, const std::string& ext, const Render& render,
                       const Progress& progress) {
    Result r;
    if (analysis.functions().empty()) {
        r.error = "No functions known yet.";
        return r;
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        r.error = "Cannot create " + dir.string() + ": " + ec.message();
        return r;
    }
    // Earlier exports of a different build leave files nothing will overwrite: remove the ones this
    // export would have made (<8 hex digits>_*<ext>) and leave everything else.
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        const std::string n = entry.path().filename().string();
        const bool ours = n.size() > 13 && n[8] == '_' && n.ends_with(ext) &&
                          std::all_of(n.begin(), n.begin() + 8, [](unsigned char c) { return std::isxdigit(c); });
        std::error_code rc;
        if (ours && entry.is_regular_file(rc) && std::filesystem::remove(entry.path(), rc)) ++r.removed;
    }
    const std::uint64_t base = pe.imageBase();
    const Lifter lifter(disassembly, analysis, base);
    const ir::Namer namer = [&](std::uint64_t va) -> std::string {
        if (va < base || va - base > 0xFFFFFFFFull) return {};
        const auto rva = static_cast<std::uint32_t>(va - base);
        const Function* f = analysis.functionAt(rva);
        if (!f) return {};
        return f->name.empty() ? "sub_" + hex8(rva) : f->name;
    };
    const std::size_t total = analysis.functions().size();
    std::size_t done = 0;
    r.logPath = dir / "export.log";
    std::ofstream log(r.logPath, std::ios::trunc);
    std::string current;
    for (const auto& [rva, f] : analysis.functions()) {
        current = hex8(rva);
        if (progress && done++ % 16 == 0) progress(done - 1, total, r.written, r.skipped, current);
        log << current << " lift" << std::endl;
        const auto fn = lifter.lift(rva);
        if (!fn) {
            ++r.skipped;  // no code at the start (e.g. forwarders, undiscovered code)
            continue;
        }
        std::string name = f.name.empty() ? "sub_" + hex8(rva) : f.name;
        for (char& c : name)
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '.' && c != '-') c = '_';
        log << current << " render " << name << std::endl;
        std::string text;
        try {
            text = render(*fn, namer);
        } catch (const std::exception& e) {
            log << current << " exception: " << e.what() << std::endl;
            ++r.failed;
            continue;
        }
        log << current << " write" << std::endl;
        std::ofstream out(dir / (hex8(rva) + "_" + name + ext), std::ios::binary);
        out << text;
        if (out) ++r.written; else ++r.failed;
    }
    log << "done" << std::endl;
    if (progress) progress(total, total, r.written, r.skipped, {});
    return r;
}

int runCommandLine(int argc, char** argv) {
    bool c = false, ir = false;
    std::filesystem::path file, out;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--export-c" || a == "--export-ir") {
            (a == "--export-c" ? c : ir) = true;
            if (i + 1 < argc) file = argv[++i];
        } else if (a == "--out" && i + 1 < argc) {
            out = argv[++i];
        } else {
            std::cerr << "Unknown argument: " << a << "\n";
            file.clear();
            c = ir = false;
            break;
        }
    }
    if (c == ir || file.empty()) {
        std::cerr << "Usage: punger.exe --export-c|--export-ir <file.dll|file.exe> [--out <folder>]\n";
        return 2;
    }
    std::string error;
    const auto pe = PeInfo::read(file, error);
    if (!pe) {
        std::cerr << "Cannot read " << file.string() << ": " << error << "\n";
        return 1;
    }
    Analysis analysis;
    std::unique_ptr<Disassembly> disassembly;
    using Clock = std::chrono::steady_clock;
    const auto seconds = [](Clock::time_point from) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - from).count() / 1000.0;
    };
    std::cout << "Analysing " << file.string() << " ..." << std::endl;
    const auto analysisStart = Clock::now();
    prepare(file, &*pe, analysis, disassembly);
    std::cout << "Analysis took " << seconds(analysisStart) << " s" << std::endl;
    if (!disassembly) {
        std::cerr << "Only x64 binaries are supported.\n";
        return 1;
    }
    if (out.empty()) out = console::executableDir() / (file.filename().string() + (c ? "_c" : "_ir"));
    const auto exportStart = Clock::now();
    const Result r = exportFunctions(*pe, analysis, *disassembly, out, c ? ".c" : ".txt", c ? cRenderer() : irRenderer(),
                                     [](std::size_t done, std::size_t total, std::size_t written, std::size_t skipped,
                                        const std::string& current) {
                                         if (done % 256 == 0 || done == total)
                                             std::cout << "Exporting: " << done << " / " << total << " (" << written
                                                       << " written, " << skipped << " skipped) " << current << std::endl;
                                     });
    if (!r.error.empty()) {
        std::cerr << r.error << "\n";
        return 1;
    }
    std::cout << "Wrote " << r.written << " functions to " << out.string() << " in " << seconds(exportStart) << " s\n";
    if (r.skipped) std::cout << r.skipped << " skipped (no code to lift)\n";
    if (r.failed) std::cout << r.failed << " failed (see " << r.logPath.string() << ")\n";
    return r.failed ? 1 : 0;
}

}  // namespace exporter
