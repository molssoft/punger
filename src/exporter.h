#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include "analysis.h"
#include "disassembly.h"
#include "ir.h"
#include "pe_info.h"

// Writing the IR or C text of every function of a binary to files, for the menu and the command line.
namespace exporter {

// The text of one function.
using Render = std::function<std::string(const ir::Function&, const ir::Namer&)>;
Render irRenderer();
Render cRenderer();

// Called now and then while exporting: functions handled so far, of how many, how many files written
// and functions skipped, and the rva being worked on (hex).
using Progress = std::function<void(std::size_t done, std::size_t total, std::size_t written, std::size_t skipped,
                                    const std::string& current)>;

struct Result {
    std::size_t written = 0, skipped = 0, failed = 0, removed = 0;
    std::filesystem::path logPath;
    std::string error;  // set when nothing could be done
};

// Loads the saved analysis of `file` if it still matches (else a fresh one from the PE headers) and
// runs discovery; `disassembly` is set when `pe` is. Saves the analysis when it changed.
void prepare(const std::filesystem::path& file, const PeInfo* pe, Analysis& analysis,
             std::unique_ptr<Disassembly>& disassembly);

// Writes <rva>_<name><ext> for each function into `dir` (created; files of an earlier export with that
// pattern are removed first) and an export.log, flushed before each step so a crash leaves its last line
// naming the function being worked on.
Result exportFunctions(const PeInfo& pe, const Analysis& analysis, const Disassembly& disassembly,
                       const std::filesystem::path& dir, const std::string& ext, const Render& render,
                       const Progress& progress);

// punger.exe --export-c|--export-ir <file> [--out <dir>]: exports without the interface. The default
// folder is the one the menu uses (<punger.exe dir>/<file name>_c or _ir). Returns the exit code.
int runCommandLine(int argc, char** argv);

}  // namespace exporter
