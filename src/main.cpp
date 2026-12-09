#include <algorithm>
#include <cctype>
#include <cstdio>
#include <vector>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <system_error>

#include "analysis.h"
#include "c_code.h"
#include "console.h"
#include "disassembly.h"
#include "drive_picker.h"
#include "file_browser.h"
#include "file_info.h"
#include "hex_view.h"
#include "ir.h"
#include "lifter.h"
#include "menu.h"
#include "menu_view.h"
#include "message_view.h"
#include "pe_info.h"
#include "settings.h"
#include "table_view.h"
#include "text_view.h"
#include "terminal.h"

// The file chosen with "Open binary". While it is set, the main menu also offers "Show file info".
std::optional<std::filesystem::path> g_selectedFile;

namespace {

std::string toUtf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

// Only .dll and .exe files can be opened (case-insensitive).
bool isSupportedBinary(const std::filesystem::path& p) {
    std::string ext = toUtf8(p.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".dll" || ext == ".exe";
}

}  // namespace

int main() {
    console::init();
    Terminal terminal(std::cout, console::readKey, console::width, console::height, console::typedChar);

    Settings settings = Settings::load();

    // Restore the file from the previous run, if it is still there.
    {
        std::error_code ec;
        if (!settings.selectedFile.empty() && std::filesystem::is_regular_file(settings.selectedFile, ec)) {
            g_selectedFile = settings.selectedFile;
        }
    }

    // Pick a file, starting in the last used folder. Returns without changing
    // g_selectedFile if the user backs out.
    auto openBinary = [&] {
        std::error_code ec;
        std::optional<std::filesystem::path> startFolder;
        if (!settings.lastFolder.empty() && std::filesystem::is_directory(settings.lastFolder, ec)) {
            startFolder = settings.lastFolder;
        }

        while (true) {
            std::filesystem::path start;
            if (startFolder) {
                start = *startFolder;
                startFolder.reset();
            } else {
                const auto drive = pickDrive(terminal);
                if (!drive) return;  // Esc on the drive list: back to the menu
                start = drive->root;
            }

            // Esc leaves to the main menu; Backspace above the top of a drive
            // comes back here, to the drive list.
            const BrowseResult result = browseFiles(terminal, start);
            if (result.kind == BrowseResult::Kind::Cancelled) return;
            if (result.kind == BrowseResult::Kind::AboveRoot) continue;

            if (!isSupportedBinary(result.file)) {
                MessageView(terminal, "Only .dll and .exe files are supported:\n" + toUtf8(result.file.filename()))
                    .show();
                startFolder = result.file.parent_path();  // back to the browser, same folder
                continue;
            }

            g_selectedFile = result.file;
            settings.lastFolder = result.file.parent_path();
            settings.selectedFile = result.file;
            settings.save();
            return;
        }
    };

    // Rebuilt every time the main menu is drawn, so it follows g_selectedFile.
    // PE data of the selected file, parsed once per file rather than on every redraw.
    std::filesystem::path peFile;
    std::optional<PeInfo> pe;
    std::string peError;
    auto loadPe = [&] {
        if (peFile != *g_selectedFile) {
            peFile = *g_selectedFile;
            pe = PeInfo::read(peFile, peError);
        }
    };

    // Analysis of the selected file: the saved sidecar if it still matches the binary,
    // otherwise a fresh one seeded from the PE headers (and saved).
    // Discovery then follows the code from the known functions and records the calls it finds.
    std::filesystem::path analysisFile;
    Analysis analysis;
    std::unique_ptr<Disassembly> disassembly;
    auto loadAnalysis = [&] {
        if (analysisFile == *g_selectedFile) return;
        analysisFile = *g_selectedFile;
        disassembly.reset();
        analysis = Analysis();
        const auto sidecar = Analysis::sidecarPath(analysisFile);
        std::string error;
        bool fresh = false;
        if (auto saved = Analysis::load(sidecar, error); saved && saved->matches(analysisFile)) {
            analysis = std::move(*saved);
        } else if (pe) {
            analysis.seedFromPe(*pe);
            analysis.bindTo(analysisFile);
            fresh = true;
        }
        if (pe) {
            disassembly = std::make_unique<Disassembly>(analysis, *pe, analysisFile);
            const auto found = disassembly->discover();
            if (fresh || found.newFunctions + found.prologueFunctions + found.pointerFunctions > 0) analysis.save(sidecar);
        }
    };

    // Opens the hex view with the disassembly column filled in when the file is x64.
    auto openHex = [&](std::optional<std::uint64_t> mark) {
        if (pe) loadAnalysis();
        HexView view(terminal, *g_selectedFile, mark, disassembly.get());
        // I: show the IR of the function the cursor is in; nothing happens outside known code.
        view.onIr = [&](std::uint64_t offset) {
            if (!pe || !disassembly) return;
            const auto rva = pe->fileOffsetToRva(offset);
            if (!rva || !disassembly->instructionAt(offset)) return;
            const Function* f = analysis.functionContaining(*rva);
            if (!f) return;
            auto hex8 = [](std::uint32_t v) {
                char buf[16];
                std::snprintf(buf, sizeof buf, "%08X", v);
                return std::string(buf);
            };
            const std::uint64_t base = pe->imageBase();
            const auto fn = Lifter(*disassembly, analysis, base).lift(f->rva);
            if (!fn) return;
            const ir::Namer namer = [&](std::uint64_t va) -> std::string {
                if (va < base || va - base > 0xFFFFFFFFull) return {};
                const auto target = static_cast<std::uint32_t>(va - base);
                const Function* t = analysis.functionAt(target);
                if (!t) return {};
                return t->name.empty() ? "sub_" + hex8(target) : t->name;
            };
            const std::string name = f->name.empty() ? "sub_" + hex8(f->rva) : f->name;
            TextView(terminal, "IR of " + name + "   (Up/Down/PgUp/PgDn: scroll, Esc: back)",
                     ir::toString(*fn, namer))
                .show();
        };
        view.show();
    };

    auto buildMainMenu = [&] {
        Menu menu(g_selectedFile ? "File: " + toUtf8(g_selectedFile->filename()) : "");
        menu.add("Open binary", openBinary);
        if (g_selectedFile) {
            loadPe();
            menu.add("Show hex view", [&] { openHex(std::nullopt); });
            menu.add("Show file info", [&] {
                std::string text = describeFile(*g_selectedFile);
                if (pe) {
                    text += "\n" + pe->describe();
                } else {
                    text += "\nCannot read binary info: " + peError + "\n";
                }
                MessageView(terminal, text).show();
            });

            if (pe) {
                loadAnalysis();
                menu.add("Show functions (" + std::to_string(analysis.functions().size()) + ")", [&] {
                    if (analysis.functions().empty()) {
                        MessageView(terminal, "No functions known yet.").show();
                        return;
                    }
                    auto hex8 = [](std::uint32_t v) {
                        char buf[16];
                        std::snprintf(buf, sizeof buf, "%08X", v);
                        return std::string(buf);
                    };
                    std::vector<TableView::Row> rows;
                    std::vector<std::uint32_t> rvas;
                    for (const auto& [rva, f] : analysis.functions()) {
                        rows.push_back({hex8(rva), toString(f.source), f.name.empty() ? "sub_" + hex8(rva) : f.name});
                        rvas.push_back(rva);
                    }
                    // Enter opens the hex view at the function; Esc returns here.
                    std::size_t selected = 0;
                    while (true) {
                        TableView view(terminal, {{"RVA", TableView::Align::Right}, {"Source"}, {"Name"}}, rows);
                        view.setHeading("Functions of " + toUtf8(g_selectedFile->filename()) +
                                        "   (Enter: show in hex view)");
                        view.setInitialSelection(selected);
                        view.show();
                        if (!view.selection()) break;
                        selected = *view.selection();
                        if (auto offset = pe->rvaToFileOffset(rvas[selected]))
                            openHex(*offset);
                        else
                            MessageView(terminal, "This function has no data in the file.").show();
                    }
                });

                menu.add("Show IR of a function", [&] {
                    if (!disassembly || analysis.functions().empty()) {
                        MessageView(terminal, "No functions known yet.").show();
                        return;
                    }
                    auto hex8 = [](std::uint32_t v) {
                        char buf[16];
                        std::snprintf(buf, sizeof buf, "%08X", v);
                        return std::string(buf);
                    };
                    std::vector<TableView::Row> rows;
                    std::vector<std::uint32_t> rvas;
                    for (const auto& [rva, f] : analysis.functions()) {
                        rows.push_back({hex8(rva), f.name.empty() ? "sub_" + hex8(rva) : f.name});
                        rvas.push_back(rva);
                    }
                    const std::uint64_t base = pe->imageBase();
                    const Lifter lifter(*disassembly, analysis, base);
                    const ir::Namer namer = [&](std::uint64_t va) -> std::string {
                        if (va < base || va - base > 0xFFFFFFFFull) return {};
                        const auto rva = static_cast<std::uint32_t>(va - base);
                        const Function* f = analysis.functionAt(rva);
                        if (!f) return {};
                        return f->name.empty() ? "sub_" + hex8(rva) : f->name;
                    };
                    // Enter lifts the function and shows its IR; Esc returns here.
                    std::size_t selected = 0;
                    while (true) {
                        TableView view(terminal, {{"RVA", TableView::Align::Right}, {"Name"}}, rows);
                        view.setHeading("Functions of " + toUtf8(g_selectedFile->filename()) + "   (Enter: show IR)");
                        view.setInitialSelection(selected);
                        view.show();
                        if (!view.selection()) break;
                        selected = *view.selection();
                        const auto fn = lifter.lift(rvas[selected]);
                        if (!fn) {
                            MessageView(terminal, "This function has no code to lift.").show();
                            continue;
                        }
                        TextView(terminal, "IR of " + fn->name + "   (Up/Down/PgUp/PgDn: scroll, Esc: back)",
                                 ir::toString(*fn, namer))
                            .show();
                    }
                });

                // Writes one file per function to <punger.exe dir>/<binary name><suffix>/<rva>_<name><ext>,
                // with the text `render` gives for it.
                using Render = std::function<std::string(const ir::Function&, const ir::Namer&)>;
                auto exportFunctions = [&](const std::string& what, const std::string& suffix, const std::string& ext,
                                           const Render& render) {
                    if (!disassembly || analysis.functions().empty()) {
                        MessageView(terminal, "No functions known yet.").show();
                        return;
                    }
                    const std::filesystem::path dir =
                        console::executableDir() / (g_selectedFile->filename().string() + suffix);
                    std::error_code ec;
                    std::filesystem::create_directories(dir, ec);
                    if (ec) {
                        MessageView(terminal, "Cannot create " + toUtf8(dir) + ": " + ec.message()).show();
                        return;
                    }
                    auto hex8 = [](std::uint32_t v) {
                        char buf[16];
                        std::snprintf(buf, sizeof buf, "%08X", v);
                        return std::string(buf);
                    };
                    // Earlier exports of a different build leave files nothing will overwrite: remove the
                    // ones this export would have made (<8 hex digits>_*<ext>) and leave everything else.
                    std::size_t removed = 0;
                    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
                        const std::string n = toUtf8(entry.path().filename());
                        const bool ours = n.size() > 13 && n[8] == '_' && n.ends_with(ext) &&
                                          std::all_of(n.begin(), n.begin() + 8, [](unsigned char c) { return std::isxdigit(c); });
                        std::error_code rc;
                        if (ours && entry.is_regular_file(rc) && std::filesystem::remove(entry.path(), rc)) ++removed;
                    }
                    const std::uint64_t base = pe->imageBase();
                    const Lifter lifter(*disassembly, analysis, base);
                    const ir::Namer namer = [&](std::uint64_t va) -> std::string {
                        if (va < base || va - base > 0xFFFFFFFFull) return {};
                        const auto rva = static_cast<std::uint32_t>(va - base);
                        const Function* f = analysis.functionAt(rva);
                        if (!f) return {};
                        return f->name.empty() ? "sub_" + hex8(rva) : f->name;
                    };
                    std::size_t written = 0, skipped = 0, failed = 0, done = 0;
                    const std::size_t total = analysis.functions().size();
                    std::ostream& out_ = terminal.out();
                    // The log is flushed before each step, so after a crash its last line names the function
                    // (and the stage) that was being worked on.
                    const std::filesystem::path logPath = dir / "export.log";
                    std::ofstream log(logPath, std::ios::trunc);
                    std::string current;
                    auto progress = [&] {
                        out_ << "\x1b[2K\rExporting " << what << ": " << done << " / " << total << " (" << written
                             << " written, " << skipped << " skipped) " << current << std::flush;
                    };
                    out_ << '\n';
                    progress();
                    for (const auto& [rva, f] : analysis.functions()) {
                        current = hex8(rva);
                        if (done++ % 16 == 0) progress();
                        log << current << " lift" << std::endl;
                        const auto fn = lifter.lift(rva);
                        if (!fn) {
                            ++skipped;  // no code at the start (e.g. forwarders, undiscovered code)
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
                            ++failed;
                            continue;
                        }
                        log << current << " write" << std::endl;
                        std::ofstream out(dir / (hex8(rva) + "_" + name + ext), std::ios::binary);
                        out << text;
                        if (out) ++written; else ++failed;
                    }
                    current.clear();
                    log << "done" << std::endl;
                    progress();
                    out_ << '\n';
                    std::string text = "Wrote " + std::to_string(written) + " functions to\n" + toUtf8(dir) + "\n";
                    if (removed) text += std::to_string(removed) + " files of an earlier export removed\n";
                    text += "Log: " + toUtf8(logPath) + "\n";
                    if (skipped) text += std::to_string(skipped) + " skipped (no code to lift)\n";
                    if (failed) text += std::to_string(failed) + " failed (see export.log)\n";
                    MessageView(terminal, text).show();
                };
                // exportFunctions is local to this block, which is gone when the entry runs: capture it by copy.
                menu.add("Export IR code", [&, exportFunctions] {
                    exportFunctions("IR", "_ir", ".txt",
                                    [](const ir::Function& fn, const ir::Namer& namer) { return ir::toString(fn, namer); });
                });
                menu.add("Export C code", [&, exportFunctions] {
                    exportFunctions("C", "_c", ".c", [](const ir::Function& fn, const ir::Namer& namer) {
                        return ccode::toString(ccode::build(fn, namer));
                    });
                });

                menu.add("Show sections (" + std::to_string(pe->sections().size()) + ")", [&] {
                    const auto& sections = pe->sections();
                    if (sections.empty()) {
                        MessageView(terminal, "This file has no sections.").show();
                        return;
                    }
                    auto hex8 = [](std::uint32_t v) {
                        char buf[16];
                        std::snprintf(buf, sizeof buf, "%08X", v);
                        return std::string(buf);
                    };
                    std::vector<TableView::Row> rows;
                    for (const SectionInfo& sec : sections) {
                        rows.push_back({sec.name, hex8(sec.virtualAddress), hex8(sec.virtualSize), hex8(sec.rawOffset),
                                        hex8(sec.rawSize), sec.flags()});
                    }
                    // Enter opens the hex view at the start of the section's data; Esc returns here.
                    std::size_t selected = 0;
                    while (true) {
                        TableView view(terminal,
                                       {{"Name"},
                                        {"RVA", TableView::Align::Right},
                                        {"Virtual size", TableView::Align::Right},
                                        {"File offset", TableView::Align::Right},
                                        {"Raw size", TableView::Align::Right},
                                        {"Flags"}},
                                       rows);
                        view.setHeading("Sections of " + toUtf8(g_selectedFile->filename()) +
                                        "   (Enter: show in hex view)");
                        view.setInitialSelection(selected);
                        view.show();
                        if (!view.selection()) break;
                        selected = *view.selection();
                        if (sections[selected].rawSize == 0)
                            MessageView(terminal, "This section has no data in the file.").show();
                        else
                            openHex(static_cast<std::uint64_t>(sections[selected].rawOffset));
                    }
                });

                menu.add("Show imports (" + std::to_string(pe->imports().size()) + ")", [&] {
                    const auto& imports = pe->imports();
                    if (imports.empty()) {
                        MessageView(terminal, "This file imports no functions.").show();
                        return;
                    }
                    std::vector<TableView::Row> rows;
                    for (const ImportedFunction& f : imports) {
                        rows.push_back({f.dll, f.name.empty() ? "#" + std::to_string(f.ordinal) : f.name});
                    }
                    TableView view(terminal, {{"DLL"}, {"Function"}}, std::move(rows));
                    view.setHeading("Imports of " + toUtf8(g_selectedFile->filename()));
                    view.show();
                });

                menu.add("Show exports (" + std::to_string(pe->exports().size()) + ")", [&] {
                    const auto& exports = pe->exports();
                    if (exports.empty()) {
                        MessageView(terminal, "This file exports no functions.").show();
                        return;
                    }
                    std::vector<TableView::Row> rows;
                    for (const ExportedFunction& f : exports) {
                        char rva[16] = "";
                        if (f.rva) std::snprintf(rva, sizeof rva, "%08X", f.rva);
                        rows.push_back({std::to_string(f.ordinal), f.name.empty() ? "(no name)" : f.name,
                                        f.forwarder.empty() ? rva : "-> " + f.forwarder});
                    }
                    // Enter on an export opens the hex view at its code; Esc returns here.
                    std::size_t selected = 0;
                    while (true) {
                        TableView view(terminal,
                                       {{"Ordinal", TableView::Align::Right}, {"Name"}, {"RVA / forwarded to"}},
                                       rows);
                        view.setHeading("Exports of " + toUtf8(g_selectedFile->filename()) +
                                        "   (Enter: show in hex view)");
                        view.setInitialSelection(selected);
                        view.show();
                        if (!view.selection()) break;
                        selected = *view.selection();

                        const ExportedFunction& f = exports[selected];
                        const auto offset = f.forwarder.empty() ? pe->rvaToFileOffset(f.rva) : std::nullopt;
                        if (!offset) {
                            MessageView(terminal, f.forwarder.empty()
                                                      ? "This export has no data in the file."
                                                      : "This export is forwarded to " + f.forwarder + ".")
                                .show();
                            continue;
                        }
                        openHex(*offset);
                    }
                });
            }
        }
        menu.addExit();
        return menu;
    };

    // Top level: Esc does nothing, only the Exit item leaves.
    MenuView mainMenu(terminal, buildMainMenu, /*escapeCloses=*/false);
    mainMenu.show();
    return 0;
}
