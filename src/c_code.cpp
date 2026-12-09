#include "c_code.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "frame.h"

namespace ccode {

namespace {

std::string hexAddr(std::uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%llX", static_cast<unsigned long long>(v));
    return buf;
}

std::string label(std::uint64_t addr) { return "loc_" + hexAddr(addr) + ":"; }

const char* const kRegNames[16] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
                                   "r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15"};

std::string join(const std::vector<std::string>& parts) {
    std::string s;
    for (const std::string& p : parts) s += (s.empty() ? "" : "; ") + p;
    return s;
}

std::string list(const std::vector<std::uint8_t>& regs) {
    std::string s;
    for (const std::uint8_t r : regs) s += (s.empty() ? "" : ", ") + std::string(kRegNames[r & 15]);
    return s;
}

}  // namespace

void addSources(Stmt& s, const std::vector<std::uint64_t>& addrs) {
    s.srcAddrs.insert(s.srcAddrs.end(), addrs.begin(), addrs.end());
    std::sort(s.srcAddrs.begin(), s.srcAddrs.end());
    s.srcAddrs.erase(std::unique(s.srcAddrs.begin(), s.srcAddrs.end()), s.srcAddrs.end());
}

Function build(const ir::Function& f, const ir::Namer& namer) {
    Function out;
    out.entry = f.entry;
    out.name = f.name;
    const ir::Frame frame = ir::analyzeFrame(f);
    for (std::size_t bi = 0; bi < f.blocks.size(); ++bi) {
        const ir::Block& b = f.blocks[bi];
        Stmt l;
        l.text = label(b.start);
        l.indent = 0;
        l.srcAddrs = {b.start};
        out.lines.push_back(std::move(l));

        // The frame boilerplate of the block is folded into one comment for the prologue and one for
        // the epilogue, each put where its first instruction was. They keep the addresses of every
        // instruction they replace.
        constexpr std::size_t kNone = static_cast<std::size_t>(-1);
        std::size_t pro = kNone, epi = kNone;
        std::vector<std::uint8_t> restored;
        std::uint64_t freed = 0;
        bool fromRbp = false;
        for (std::size_t i = 0; i < b.insts.size(); ++i) {
            const ir::Inst& in = b.insts[i];
            const ir::FrameKind k = frame.at(bi, i);
            if (k == ir::FrameKind::None) {
                Stmt s;
                s.text = ir::toString(b, i, namer) + ";";
                s.srcAddrs = {in.addr};
                out.lines.push_back(std::move(s));
                continue;
            }
            const bool isEpilogue = k == ir::FrameKind::RestoreReg || k == ir::FrameKind::FrameFree;
            std::size_t& slot = isEpilogue ? epi : pro;
            if (slot == kNone) {
                slot = out.lines.size();
                out.lines.emplace_back();
            }
            addSources(out.lines[slot], {in.addr});
            if (k == ir::FrameKind::RestoreReg && in.op == ir::Op::Load) restored.push_back(in.dst.reg);
            if (k == ir::FrameKind::FrameFree && (in.op == ir::Op::Mov || in.op == ir::Op::Lea)) fromRbp = true;
            if (k == ir::FrameKind::FrameFree && in.b.kind == ir::Operand::Kind::Imm)
                freed += static_cast<std::uint64_t>(in.op == ir::Op::Sub ? -in.b.imm : in.b.imm);
        }
        auto hex = [](std::uint64_t v) {
            char num[32];
            std::snprintf(num, sizeof num, "0x%llX", static_cast<unsigned long long>(v));
            return std::string(num);
        };
        if (pro != kNone) {
            std::vector<std::string> parts;
            if (!frame.savedRegs.empty()) parts.push_back("saves " + list(frame.savedRegs));
            if (frame.reserved) parts.push_back("reserves " + hex(frame.reserved) + " bytes of stack");
            if (frame.framePointer) parts.push_back("sets up rbp as frame pointer");
            if (frame.spilledArgs) {
                static const std::uint8_t kArg[4] = {1, 2, 8, 9};
                std::vector<std::uint8_t> args;
                for (int n = 0; n < 4; ++n)
                    if (frame.spilledArgs >> n & 1) args.push_back(kArg[n]);
                parts.push_back("spills " + list(args) + " to home space");
            }
            out.lines[pro].text = "/* prologue: " + join(parts) + " */";
        }
        if (epi != kNone) {
            std::vector<std::string> parts;
            if (!restored.empty()) parts.push_back("restores " + list(restored));
            if (fromRbp) parts.push_back("restores rsp from rbp");
            if (freed) parts.push_back("releases " + hex(freed) + " bytes of stack");
            out.lines[epi].text = "/* epilogue: " + (parts.empty() ? std::string("frame") : join(parts)) + " */";
        }
        // The IR shows an implicit fall-through; in C it has to be an explicit jump unless the
        // next block follows directly, which build() cannot tell yet, so say it as a comment.
        if (b.fallthrough) {
            Stmt s;
            const bool br = !b.insts.empty() && b.insts.back().op == ir::Op::Br;
            s.text = br ? "/* else */ goto loc_" + hexAddr(*b.fallthrough) + ";"
                        : "/* falls into loc_" + hexAddr(*b.fallthrough) + " */";
            if (!b.insts.empty()) s.srcAddrs = {b.insts.back().addr};
            out.lines.push_back(std::move(s));
        }
    }
    return out;
}

std::string toString(const Function& f) {
    std::string out = "// " + (f.name.empty() ? std::string("function") : f.name) + " @ 0x" + hexAddr(f.entry) + "\n";
    for (const Stmt& s : f.lines) {
        std::string line(static_cast<std::size_t>(std::max(s.indent, 0)) * 4, ' ');
        line += s.text;
        if (!s.srcAddrs.empty()) {
            line += "  // ";
            if (s.srcAddrs.size() <= 2) {
                for (std::size_t i = 0; i < s.srcAddrs.size(); ++i) {
                    if (i) line += ", ";
                    line += hexAddr(s.srcAddrs[i]);
                }
            } else {
                line += hexAddr(s.srcAddrs.front()) + ".." + hexAddr(s.srcAddrs.back());
            }
        }
        out += line + "\n";
    }
    return out;
}

std::vector<std::uint64_t> parseSources(const std::string& line) {
    std::vector<std::uint64_t> addrs;
    const std::size_t at = line.rfind("  // ");
    if (at == std::string::npos) return addrs;
    const char* p = line.c_str() + at + 5;
    while (*p) {
        char* end = nullptr;
        const std::uint64_t v = std::strtoull(p, &end, 16);
        if (end == p) return {};  // not an address list: some other trailing comment
        addrs.push_back(v);
        p = end;
        if (p[0] == ',' && p[1] == ' ') p += 2;
        else if (p[0] == '.' && p[1] == '.') p += 2;
        else break;
    }
    if (*p) return {};
    return addrs;
}

}  // namespace ccode
