#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

class Analysis;
class PeInfo;

// Finds the x86-64 code of a binary and turns it into text for the hex view's disassembly column.
//
// Discovery is recursive descent: starting from every known function, instructions are decoded
// one after another until the flow ends (ret, jmp, int3, hlt, ud2). Conditional and
// unconditional jump targets are followed, and so are call targets, which also become new
// functions in the Analysis (Source::CallXref). Only what is reached this way counts as code.
// Bytes in a code range that discovery did not reach are shown as '?', never as guesses.
//
// After the descent two scans add more roots, and the descent runs again from them:
//  - prologue scan: in code not reached yet, a position right after padding (int3, nop) or a ret
//    that starts like a typical function (sub rsp, N / push of a saved register / store to the
//    shadow space) becomes a function (Source::PrologueScan).
//  - pointer scan: 8-byte aligned values in non-code sections that point into unreached code,
//    either to something that starts like a function or as part of a run of two or more such
//    pointers (vtables), become functions (Source::PointerScan).
//
// Only x64 files are handled; for anything else discover() does nothing and rows are empty.
class Disassembly {
public:
    struct Result {
        std::size_t instructions = 0;
        std::size_t newFunctions = 0;    // found through call targets
        std::size_t prologueFunctions = 0;  // found by the prologue scan
        std::size_t pointerFunctions = 0;   // found by the pointer scan
    };

    // `analysis` is modified by discover() and must outlive this object.
    Disassembly(Analysis& analysis, const PeInfo& pe, std::filesystem::path file);
    ~Disassembly();
    Disassembly(const Disassembly&) = delete;
    Disassembly& operator=(const Disassembly&) = delete;

    // Guessing scans (prologue, pointer) run only when this is set. Off by default: with it off,
    // only what the descent reaches from facts in the file counts as code.
    bool heuristics = false;

    // Reads the code ranges and runs the descent. Safe to call again; it starts over.
    Result discover();

    // A decoded instruction, by file offset.
    struct Instruction {
        std::uint64_t offset = 0;
        std::uint32_t length = 0;
        std::string text;  // as the formatter writes it, without a function name
    };

    // The code bytes from `rva` to the end of the code range that holds it (empty if `rva` is not
    // in code that has been loaded). Valid until the next discover().
    std::span<const std::uint8_t> codeAt(std::uint32_t rva) const;

    // The instruction that covers file byte `offset`; nullopt if discovery did not reach it.
    std::optional<Instruction> instructionAt(std::uint64_t offset) const;
    // Start of the first instruction after / the last instruction before `offset`.
    std::optional<std::uint64_t> nextInstruction(std::uint64_t offset) const;
    std::optional<std::uint64_t> previousInstruction(std::uint64_t offset) const;

    // For a call or jump with a constant (relative) target: the file offset of that target, if it
    // lies in code. `offset` may be any byte of the instruction. Indirect branches have none.
    std::optional<std::uint64_t> branchTarget(std::uint64_t offset) const;

    // Wraps one instruction in rowText() in the strings `on` / `off` (e.g. terminal styles).
    struct Highlight {
        std::uint64_t offset = 0;  // start of the instruction
        std::string on, off;
    };

    // Text for the file bytes [offset, offset + count): the instructions that start there,
    // joined with "; " (a function start gets "name: " in front), and one '?' for each byte
    // of code range that discovery did not reach (except 0xCC padding, shown as "int3" / "int3 xN"). Bytes that only continue an instruction
    // from an earlier row add nothing. Empty when the stretch is not in a code range.
    // At most `maxWidth` characters of text are kept; the highlight strings do not count.
    std::string rowText(std::uint64_t offset, std::size_t count, const Highlight* highlight = nullptr,
                        std::size_t maxWidth = static_cast<std::size_t>(-1)) const;

private:
    struct Block {
        std::uint64_t fileStart = 0;
        std::uint64_t size = 0;
        std::uint32_t rva = 0;
        std::vector<std::uint8_t> bytes;
        std::vector<std::uint8_t> insnLen;  // per byte: length of the instruction starting there, else 0
    };

    Block* blockForRva(std::uint32_t rva);
    const Block* blockForOffset(std::uint64_t offset) const;
    std::string decodeText(const Block& b, std::uint32_t rel) const;

    Analysis& analysis_;
    std::uint64_t imageBase_ = 0;
    std::filesystem::path file_;
    std::vector<Block> blocks_;  // code, sorted by fileStart
    std::vector<Block> dataBlocks_;  // non-executable sections, for the pointer scan
    struct Impl;
    std::unique_ptr<Impl> impl_;  // Zydis decoder / formatter state
};
