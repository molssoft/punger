#include "disassembly.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <optional>

#include <Zydis/Zydis.h>

#include "analysis.h"
#include "pe_info.h"

struct Disassembly::Impl {
    ZydisDecoder decoder;
    ZydisFormatter formatter;
    Impl() {
        ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
        ZydisFormatterInit(&formatter, ZYDIS_FORMATTER_STYLE_INTEL);
    }
};

Disassembly::~Disassembly() = default;

Disassembly::Disassembly(Analysis& analysis, const PeInfo& pe, std::filesystem::path file)
    : analysis_(analysis), imageBase_(pe.imageBase()), file_(std::move(file)) {
    if (!pe.is64Bit() || pe.machine() != 0x8664) return;  // x64 only
    impl_ = std::make_unique<Impl>();

    for (const Range& r : analysis.ranges()) {
        if (r.kind != RangeKind::Code) continue;
        // The part of the range that is backed by file data in the section holding its start.
        for (const SectionInfo& s : pe.sections()) {
            if (r.start < s.virtualAddress || r.start - s.virtualAddress >= s.rawSize) continue;
            const std::uint32_t inSection = r.start - s.virtualAddress;
            Block b;
            b.rva = r.start;
            b.fileStart = static_cast<std::uint64_t>(s.rawOffset) + inSection;
            b.size = std::min<std::uint64_t>(r.end - r.start, s.rawSize - inSection);
            blocks_.push_back(std::move(b));
            break;
        }
    }
    std::sort(blocks_.begin(), blocks_.end(), [](const Block& a, const Block& b) { return a.fileStart < b.fileStart; });

    constexpr std::uint32_t kExecutable = 0x20000000, kCode = 0x00000020;
    for (const SectionInfo& s : pe.sections()) {
        if ((s.characteristics & (kExecutable | kCode)) || s.rawSize == 0) continue;
        Block b;
        b.rva = s.virtualAddress;
        b.fileStart = s.rawOffset;
        b.size = std::min<std::uint32_t>(s.rawSize, s.virtualSize ? s.virtualSize : s.rawSize);
        dataBlocks_.push_back(std::move(b));
    }
}

Disassembly::Block* Disassembly::blockForRva(std::uint32_t rva) {
    for (Block& b : blocks_)
        if (rva >= b.rva && rva - b.rva < b.bytes.size()) return &b;
    return nullptr;
}

const Disassembly::Block* Disassembly::blockForOffset(std::uint64_t offset) const {
    auto it = std::upper_bound(blocks_.begin(), blocks_.end(), offset,
                               [](std::uint64_t o, const Block& b) { return o < b.fileStart; });
    if (it == blocks_.begin()) return nullptr;
    --it;
    return offset - it->fileStart < it->bytes.size() ? &*it : nullptr;
}

std::span<const std::uint8_t> Disassembly::codeAt(std::uint32_t rva) const {
    for (const Block& b : blocks_)
        if (rva >= b.rva && rva - b.rva < b.bytes.size()) return {b.bytes.data() + (rva - b.rva), b.bytes.size() - (rva - b.rva)};
    return {};
}

Disassembly::Result Disassembly::discover() {
    Result result;
    if (!impl_) return result;

    // Load the code and forget any earlier run.
    std::ifstream in(file_, std::ios::binary);
    if (!in) return result;
    auto load = [&](Block& b) {
        b.bytes.assign(static_cast<std::size_t>(b.size), 0);
        in.clear();
        in.seekg(static_cast<std::streamoff>(b.fileStart));
        in.read(reinterpret_cast<char*>(b.bytes.data()), static_cast<std::streamsize>(b.size));
        b.bytes.resize(static_cast<std::size_t>(std::max<std::streamsize>(in.gcount(), 0)));
        b.insnLen.assign(b.bytes.size(), 0);
    };
    for (Block& b : blocks_) load(b);
    for (Block& b : dataBlocks_) load(b);

    // Decodes from every address in `work` until the flows end. Call targets become functions.
    auto descend = [&](std::vector<std::uint32_t> work) {
        while (!work.empty()) {
            std::uint32_t rva = work.back();
            work.pop_back();
            Block* b = blockForRva(rva);
            if (!b) continue;

            // Follow one stretch of straight-line code.
            while (true) {
                std::uint32_t rel = rva - b->rva;
                if (rel >= b->bytes.size() || b->insnLen[rel]) break;  // end of code, or already seen

                ZydisDecodedInstruction insn;
                ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
                if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&impl_->decoder, b->bytes.data() + rel,
                                                         b->bytes.size() - rel, &insn, ops)))
                    break;  // not an instruction: the path ends here
                b->insnLen[rel] = insn.length;
                ++result.instructions;

                const bool isCall = insn.meta.category == ZYDIS_CATEGORY_CALL;
                const bool isJump =
                    insn.meta.category == ZYDIS_CATEGORY_UNCOND_BR || insn.meta.category == ZYDIS_CATEGORY_COND_BR;
                if (isCall || isJump) {
                    // A direct branch has a relative immediate; indirect ones have no known target.
                    if (insn.operand_count_visible > 0 && ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE &&
                        ops[0].imm.is_relative) {
                        ZyanU64 target = 0;
                        const ZyanU64 here = imageBase_ + rva;
                        if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&insn, &ops[0], here, &target)) &&
                            target >= imageBase_ && target - imageBase_ <= 0xFFFFFFFFull) {
                            const std::uint32_t t = static_cast<std::uint32_t>(target - imageBase_);
                            if (blockForRva(t)) {
                                if (isCall && !analysis_.functionAt(t)) {
                                    analysis_.addFunction(t, Source::CallXref);
                                    ++result.newFunctions;
                                }
                                work.push_back(t);
                            }
                        }
                    }
                }

                // The flow ends at returns, jumps, and padding / traps. Calls and conditional
                // branches fall through.
                const bool ends = insn.meta.category == ZYDIS_CATEGORY_RET ||
                                  insn.meta.category == ZYDIS_CATEGORY_UNCOND_BR ||
                                  insn.mnemonic == ZYDIS_MNEMONIC_INT3 || insn.mnemonic == ZYDIS_MNEMONIC_HLT ||
                                  insn.mnemonic == ZYDIS_MNEMONIC_UD2;
                if (ends) break;
                rva += insn.length;
            }
        }
    };

    // True if the bytes at `rel` start like a compiler-generated function: the first instruction
    // is sub rsp, imm / push of rbp, rbx, rsi, rdi, r12-r15 / a store to [rsp+x] (shadow space),
    // and the next few instructions decode cleanly.
    auto looksLikeFunctionStart = [&](const Block& b, std::uint32_t rel) {
        std::size_t pos = rel;
        for (int i = 0; i < 4; ++i) {
            ZydisDecodedInstruction insn;
            ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
            if (pos >= b.bytes.size() ||
                !ZYAN_SUCCESS(ZydisDecoderDecodeFull(&impl_->decoder, b.bytes.data() + pos, b.bytes.size() - pos,
                                                     &insn, ops)))
                return false;
            if (i == 0) {
                bool ok = false;
                if (insn.mnemonic == ZYDIS_MNEMONIC_SUB && ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                    ops[0].reg.value == ZYDIS_REGISTER_RSP && ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    ok = true;
                } else if (insn.mnemonic == ZYDIS_MNEMONIC_PUSH && ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    switch (ops[0].reg.value) {
                        case ZYDIS_REGISTER_RBP: case ZYDIS_REGISTER_RBX: case ZYDIS_REGISTER_RSI:
                        case ZYDIS_REGISTER_RDI: case ZYDIS_REGISTER_R12: case ZYDIS_REGISTER_R13:
                        case ZYDIS_REGISTER_R14: case ZYDIS_REGISTER_R15: ok = true; break;
                        default: break;
                    }
                } else if (insn.mnemonic == ZYDIS_MNEMONIC_MOV && ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY &&
                           ops[0].mem.base == ZYDIS_REGISTER_RSP && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    ok = true;
                }
                if (!ok) return false;
            } else if (insn.meta.category == ZYDIS_CATEGORY_RET || insn.mnemonic == ZYDIS_MNEMONIC_INT3) {
                return false;
            }
            pos += insn.length;
        }
        return true;
    };

    // Descent from the known functions first.
    {
        std::vector<std::uint32_t> work;
        for (const auto& [rva, f] : analysis_.functions()) work.push_back(rva);
        descend(std::move(work));
    }

    // Marks which bytes belong to a decoded instruction.
    auto coverage = [](const Block& b) {
        std::vector<bool> covered(b.bytes.size(), false);
        for (std::size_t i = 0; i < b.insnLen.size(); ++i)
            for (std::size_t k = 0; k < b.insnLen[i]; ++k) covered[i + k] = true;
        return covered;
    };
    auto isPadding = [](std::uint8_t v) { return v == 0xCC || v == 0x90; };

    // Prologue scan. Repeats while it finds something, since new code can expose new gaps.
    for (bool again = heuristics; again;) {
        again = false;
        std::vector<std::uint32_t> roots;
        for (Block& b : blocks_) {
            const std::vector<bool> covered = coverage(b);
            for (std::uint32_t p = 0; p < b.bytes.size(); ++p) {
                if (covered[p] || isPadding(b.bytes[p])) continue;
                const bool afterPadding = p > 0 && (isPadding(b.bytes[p - 1]) || b.bytes[p - 1] == 0xC3);
                const bool afterCode = p > 0 && covered[p - 1];
                if (!(p == 0 || afterPadding || afterCode)) continue;
                if (!looksLikeFunctionStart(b, p)) continue;
                const std::uint32_t rva = b.rva + p;
                if (analysis_.functionAt(rva)) continue;
                if (analysis_.addFunction(rva, Source::PrologueScan)) {
                    ++result.prologueFunctions;
                    roots.push_back(rva);
                }
            }
        }
        if (!roots.empty()) {
            descend(std::move(roots));
            again = true;
        }
    }

    // Pointer scan (heuristic). A candidate is an aligned qword that points at a byte of code no instruction
    // covers yet. Accepted if it starts like a function, or if it sits in a run of 2+ candidates.
    if (heuristics) {
        std::vector<std::vector<bool>> cov;
        for (const Block& b : blocks_) cov.push_back(coverage(b));

        auto candidate = [&](std::uint64_t value) -> std::optional<std::uint32_t> {
            if (value < imageBase_ || value - imageBase_ > 0xFFFFFFFFull) return std::nullopt;
            const std::uint32_t rva = static_cast<std::uint32_t>(value - imageBase_);
            for (std::size_t i = 0; i < blocks_.size(); ++i) {
                const Block& b = blocks_[i];
                if (rva < b.rva || rva - b.rva >= b.bytes.size()) continue;
                if (cov[i][rva - b.rva] || analysis_.functionAt(rva)) return std::nullopt;
                return rva;
            }
            return std::nullopt;
        };
        auto startsLikeFunction = [&](std::uint32_t rva) {
            const Block* b = nullptr;
            for (const Block& blk : blocks_)
                if (rva >= blk.rva && rva - blk.rva < blk.bytes.size()) b = &blk;
            return b && looksLikeFunctionStart(*b, rva - b->rva);
        };

        std::vector<std::uint32_t> roots;
        for (const Block& d : dataBlocks_) {
            std::size_t run = 0;  // candidates in a row ending before the current slot
            std::vector<std::uint32_t> runRvas;
            auto flush = [&]() {
                for (std::uint32_t rva : runRvas)
                    if ((runRvas.size() >= 2 || startsLikeFunction(rva)) && !analysis_.functionAt(rva) &&
                        analysis_.addFunction(rva, Source::PointerScan)) {
                        ++result.pointerFunctions;
                        roots.push_back(rva);
                    }
                runRvas.clear();
                run = 0;
            };
            for (std::size_t off = 0; off + 8 <= d.bytes.size(); off += 8) {
                std::uint64_t value = 0;
                for (int k = 7; k >= 0; --k) value = (value << 8) | d.bytes[off + k];
                if (auto rva = candidate(value)) {
                    runRvas.push_back(*rva);
                    ++run;
                } else if (run) {
                    flush();
                }
            }
            flush();
        }
        if (!roots.empty()) descend(std::move(roots));
    }
    return result;
}

std::string Disassembly::decodeText(const Block& b, std::uint32_t rel) const {
    ZydisDecodedInstruction insn;
    ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
    if (ZYAN_SUCCESS(ZydisDecoderDecodeFull(&impl_->decoder, b.bytes.data() + rel, b.bytes.size() - rel, &insn, ops))) {
        char text[256];
        const ZyanU64 address = imageBase_ + b.rva + rel;
        if (ZYAN_SUCCESS(ZydisFormatterFormatInstruction(&impl_->formatter, &insn, ops, insn.operand_count_visible, text,
                                                         sizeof text, address, ZYAN_NULL)))
            return text;
    }
    return "?";
}

std::optional<Disassembly::Instruction> Disassembly::instructionAt(std::uint64_t offset) const {
    if (!impl_) return std::nullopt;
    const Block* b = blockForOffset(offset);
    if (!b) return std::nullopt;
    const std::uint32_t rel = static_cast<std::uint32_t>(offset - b->fileStart);
    for (std::uint32_t k = 0; k < 15 && k <= rel; ++k) {
        const std::uint32_t len = b->insnLen[rel - k];
        if (len > k) return Instruction{offset - k, len, decodeText(*b, rel - k)};
    }
    return std::nullopt;
}

std::optional<std::uint64_t> Disassembly::branchTarget(std::uint64_t offset) const {
    const auto at = instructionAt(offset);
    if (!at) return std::nullopt;
    const Block* b = blockForOffset(at->offset);
    const std::uint32_t rel = static_cast<std::uint32_t>(at->offset - b->fileStart);

    ZydisDecodedInstruction insn;
    ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
    if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&impl_->decoder, b->bytes.data() + rel, b->bytes.size() - rel, &insn, ops)))
        return std::nullopt;
    const auto cat = insn.meta.category;
    if (cat != ZYDIS_CATEGORY_CALL && cat != ZYDIS_CATEGORY_UNCOND_BR && cat != ZYDIS_CATEGORY_COND_BR)
        return std::nullopt;
    if (insn.operand_count_visible == 0 || ops[0].type != ZYDIS_OPERAND_TYPE_IMMEDIATE || !ops[0].imm.is_relative)
        return std::nullopt;

    ZyanU64 target = 0;
    if (!ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&insn, &ops[0], imageBase_ + b->rva + rel, &target)) ||
        target < imageBase_ || target - imageBase_ > 0xFFFFFFFFull)
        return std::nullopt;
    const std::uint32_t rva = static_cast<std::uint32_t>(target - imageBase_);
    for (const Block& t : blocks_)
        if (rva >= t.rva && rva - t.rva < t.bytes.size()) return t.fileStart + (rva - t.rva);
    return std::nullopt;
}

std::optional<std::uint64_t> Disassembly::nextInstruction(std::uint64_t offset) const {
    for (const Block& b : blocks_) {
        if (b.fileStart + b.bytes.size() <= offset + 1) continue;
        for (std::size_t i = offset + 1 > b.fileStart ? offset + 1 - b.fileStart : 0; i < b.insnLen.size(); ++i)
            if (b.insnLen[i]) return b.fileStart + i;
    }
    return std::nullopt;
}

std::optional<std::uint64_t> Disassembly::previousInstruction(std::uint64_t offset) const {
    for (auto it = blocks_.rbegin(); it != blocks_.rend(); ++it) {
        if (it->fileStart >= offset) continue;
        std::size_t i = static_cast<std::size_t>(std::min<std::uint64_t>(offset - it->fileStart, it->insnLen.size()));
        while (i > 0)
            if (it->insnLen[--i]) return it->fileStart + i;
    }
    return std::nullopt;
}

std::string Disassembly::rowText(std::uint64_t offset, std::size_t count, const Highlight* highlight,
                                 std::size_t maxWidth) const {
    if (!impl_ || count == 0) return {};
    const Block* b = blockForOffset(offset);
    if (!b) return {};

    const std::uint32_t from = static_cast<std::uint32_t>(offset - b->fileStart);
    const std::uint32_t to = static_cast<std::uint32_t>(std::min<std::uint64_t>(from + count, b->bytes.size()));

    // Bytes at the start of the row may continue an instruction from the row before.
    std::uint32_t pos = from;
    for (std::uint32_t k = 1; k <= 15 && k <= from; ++k) {
        const std::uint32_t len = b->insnLen[from - k];
        if (len > k) {
            pos = from - k + len;
            break;
        }
    }

    struct Entry {
        std::string text;
        std::uint64_t start;
        bool unknown;
        std::size_t padding = 0;  // > 0: a run of this many 0xCC bytes
    };
    std::vector<Entry> entries;
    while (pos < to) {
        if (const std::uint32_t len = b->insnLen[pos]) {
            std::string s;
            if (const Function* f = analysis_.functionAt(b->rva + pos)) {
                char sub[24];
                std::snprintf(sub, sizeof sub, "sub_%X", f->rva);
                s = (f->name.empty() ? std::string(sub) : f->name) + ": ";
            }
            entries.push_back({s + decodeText(*b, pos), b->fileStart + pos, false});
            pos += len;
        } else if (b->bytes[pos] == 0xCC) {
            // Padding between functions: shown for what it is, as one entry per run.
            if (!entries.empty() && entries.back().padding) ++entries.back().padding;
            else entries.push_back({"", b->fileStart + pos, false, 1});
            entries.back().text = entries.back().padding == 1 ? "int3" : "int3 x" + std::to_string(entries.back().padding);
            ++pos;
        } else {
            // One '?' per undiscovered byte; consecutive ones run together.
            if (!entries.empty() && entries.back().unknown) entries.back().text += '?';
            else entries.push_back({"?", b->fileStart + pos, true});
            ++pos;
        }
    }

    std::string out;
    std::size_t visible = 0;
    bool full = false;
    auto put = [&](const std::string& s) {
        for (char ch : s) {
            if (visible >= maxWidth) { full = true; return; }
            out += ch;
            ++visible;
        }
    };
    for (std::size_t i = 0; i < entries.size() && !full; ++i) {
        if (i) put("; ");
        const bool hl = highlight && !entries[i].unknown && entries[i].start == highlight->offset;
        if (hl) out += highlight->on;
        put(entries[i].text);
        if (hl) out += highlight->off;
    }
    return out;
}
