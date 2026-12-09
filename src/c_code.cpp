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

constexpr std::uint8_t kArgRegs[4] = {1, 2, 8, 9};  // rcx, rdx, r8, r9

void addMem(const ir::Operand& o, std::uint32_t& mask) {
    if (o.kind == ir::Operand::Kind::Reg) mask |= 1u << (o.reg & 15);
    else if (o.kind == ir::Operand::Kind::Mem) {
        if (o.mem.base >= 0) mask |= 1u << (o.mem.base & 15);
        if (o.mem.index >= 0) mask |= 1u << (o.mem.index & 15);
    }
}

// Registers read by `in` (as operands or address components).
std::uint32_t readMask(const ir::Inst& in) {
    std::uint32_t m = 0;
    addMem(in.a, m);
    addMem(in.b, m);
    if (in.dst.kind == ir::Operand::Kind::Mem) addMem(in.dst, m);
    // A conditional or partial-width write also depends on the old value.
    if (in.dst.kind == ir::Operand::Kind::Reg && (in.op == ir::Op::CMov || in.dst.size < 4)) addMem(in.dst, m);
    return m;
}

bool isBarrier(ir::Op op) {
    switch (op) {
        case ir::Op::Call: case ir::Op::Asm: case ir::Op::Intrinsic: case ir::Op::Jmp: case ir::Op::Br:
        case ir::Op::JmpInd: case ir::Op::Ret: case ir::Op::Trap:
            return true;
        default:
            return false;
    }
}

// For the call at `ci`: which instructions just before it set up its arguments, and so can be
// written as the call's argument list. An assignment to rcx / rdx / r8 / r9 is moved down to the
// call when nothing in between reads that register, writes one of the assignment's sources or
// (for a load) writes memory. Result: (argument index, instruction index) pairs.
std::vector<std::pair<int, std::size_t>> findCallArgs(const ir::Block& b, std::size_t ci, const ir::Frame& frame,
                                                      std::size_t bi) {
    std::vector<std::pair<int, std::size_t>> found;
    std::uint32_t readAfter = 0, writtenAfter = 0;
    bool memWritten = false;
    bool decided[4] = {};
    addMem(b.insts[ci].a, readAfter);  // an indirect call reads its target
    for (std::size_t i = ci; i-- > 0;) {
        const ir::Inst& in = b.insts[i];
        if (isBarrier(in.op)) break;
        if (in.dst.kind == ir::Operand::Kind::Reg) {
            for (int n = 0; n < 4; ++n) {
                if (decided[n] || in.dst.reg != kArgRegs[n]) continue;
                decided[n] = true;
                const bool simple = (in.op == ir::Op::Mov || in.op == ir::Op::Load || in.op == ir::Op::Lea ||
                                     in.op == ir::Op::ZExt || in.op == ir::Op::SExt) &&
                                    !in.dst.high8 && (in.dst.size == 4 || in.dst.size == 8) &&
                                    in.a.kind != ir::Operand::Kind::Xmm &&
                                    frame.at(bi, i) == ir::FrameKind::None;
                if (simple && !(readAfter >> in.dst.reg & 1) && !(readMask(in) & writtenAfter) &&
                    !(in.op == ir::Op::Load && memWritten))
                    found.emplace_back(n, i);
            }
        }
        readAfter |= readMask(in);
        if (in.dst.kind == ir::Operand::Kind::Reg) writtenAfter |= 1u << (in.dst.reg & 15);
        if (in.op == ir::Op::Store) memWritten = true;
    }
    return found;
}

// The flag-setting comparisons of `b` that the branches / setcc / cmov after them already say in
// their own text ("if (eax <s 10) ..."): dropped, their addresses go to those consumers.
// A comparison stays if the flags may still be read in another block.
void findFoldedCompares(const ir::Block& b, std::vector<bool>& dropped,
                        std::vector<std::vector<std::uint64_t>>& extra) {
    const std::size_t n = b.insts.size();
    std::vector<std::vector<std::size_t>> consumers(n);
    for (std::size_t i = 0; i < n; ++i) {
        const ir::Op op = b.insts[i].op;
        if (op != ir::Op::Br && op != ir::Op::SetCC && op != ir::Op::CMov) continue;
        if (ir::resolveCondition(b, i).rel == ir::Rel::Unknown) continue;
        std::size_t j = i;
        while (j > 0 && b.insts[j - 1].flags == ir::FlagEffect::None) --j;
        if (j == 0) continue;
        consumers[j - 1].push_back(i);
    }
    for (std::size_t j = 0; j < n; ++j) {
        const ir::Op op = b.insts[j].op;
        if (consumers[j].empty() || (op != ir::Op::Cmp && op != ir::Op::Test && op != ir::Op::FCmp && op != ir::Op::Bt))
            continue;
        bool laterWriter = false;
        for (std::size_t k = j + 1; k < n; ++k)
            if (b.insts[k].flags != ir::FlagEffect::None) laterWriter = true;
        const bool endsInBr = b.insts[n - 1].op == ir::Op::Br && consumers[j].back() == n - 1;
        if (!laterWriter && !endsInBr) continue;
        dropped[j] = true;
        for (const std::size_t c : consumers[j]) extra[c].push_back(b.insts[j].addr);
    }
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
    int condCount = 0;
    // A branch whose flags arrive from several blocks, each with its own producer, tests one
    // variable that every producer assigns right after it, from its own operands. Only when every
    // path ends in a producer the resolver understands.
    std::vector<std::vector<std::vector<Stmt>>> pathAfter(f.blocks.size());
    std::vector<std::vector<std::string>> pathVar(f.blocks.size());
    for (std::size_t bi = 0; bi < f.blocks.size(); ++bi) {
        pathAfter[bi].resize(f.blocks[bi].insts.size());
        pathVar[bi].resize(f.blocks[bi].insts.size());
    }
    for (std::size_t bi = 0; bi < f.blocks.size(); ++bi) {
        const ir::Block& b = f.blocks[bi];
        for (std::size_t i = 0; i < b.insts.size(); ++i) {
            const ir::Op op = b.insts[i].op;
            if (op != ir::Op::Br && op != ir::Op::SetCC && op != ir::Op::CMov) continue;
            if (ir::resolveCondition(f, bi, i).rel != ir::Rel::Unknown) continue;
            const std::vector<ir::FlagPath> paths = ir::resolveConditionPaths(f, bi, i);
            if (paths.empty()) continue;
            bool usable = true;
            for (const ir::FlagPath& p : paths)
                if (frame.at(p.block, p.inst) != ir::FrameKind::None) usable = false;
            if (!usable) continue;
            pathVar[bi][i] = "cond" + std::to_string(++condCount);
            for (const ir::FlagPath& p : paths) {
                Stmt d;
                d.text = pathVar[bi][i] + " = (" + ir::toString(p.cond) + ");";
                d.srcAddrs = {f.blocks[p.block].insts[p.inst].addr};
                pathAfter[p.block][p.inst].push_back(std::move(d));
            }
        }
    }
    // The entry block goes first, as the code starts there; the others keep their address order.
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < f.blocks.size(); ++i)
        if (f.blocks[i].start == f.entry) order.push_back(i);
    for (std::size_t i = 0; i < f.blocks.size(); ++i)
        if (f.blocks[i].start != f.entry) order.push_back(i);
    for (std::size_t oi = 0; oi < order.size(); ++oi) {
        const std::size_t bi = order[oi];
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
        // Argument set-up folded into calls: instruction index -> folded away; call index -> its arguments.
        std::vector<bool> folded(b.insts.size(), false);
        std::vector<std::vector<std::pair<int, std::size_t>>> callArgs(b.insts.size());
        for (std::size_t i = 0; i < b.insts.size(); ++i) {
            if (b.insts[i].op != ir::Op::Call) continue;
            callArgs[i] = findCallArgs(b, i, frame, bi);
            for (const auto& arg : callArgs[i]) folded[arg.second] = true;
        }
        std::vector<std::vector<std::uint64_t>> extra(b.insts.size());
        findFoldedCompares(b, folded, extra);
        // A branch whose flags were set earlier in the block but whose compared operand was changed
        // since cannot say its condition in the operands it has now. The condition is evaluated into
        // a variable right after the instruction that set the flags, and the branch tests that.
        std::vector<std::vector<Stmt>> after(b.insts.size());
        std::vector<std::string> condVar(b.insts.size());
        for (std::size_t i = 0; i < b.insts.size(); ++i) {
            const ir::Op op = b.insts[i].op;
            if (op != ir::Op::Br && op != ir::Op::SetCC && op != ir::Op::CMov) continue;
            if (ir::resolveCondition(f, bi, i).rel != ir::Rel::Unknown) continue;
            std::size_t j = i;
            while (j > 0 && b.insts[j - 1].flags == ir::FlagEffect::None) --j;
            if (j == 0 || frame.at(bi, j - 1) != ir::FrameKind::None) continue;
            ir::Block pair;
            pair.insts = {b.insts[j - 1], b.insts[i]};
            const ir::Condition c = ir::resolveCondition(pair, 1);
            if (c.rel == ir::Rel::Unknown) continue;
            condVar[i] = "cond" + std::to_string(++condCount);
            Stmt d;
            d.text = condVar[i] + " = (" + ir::toString(c) + ");";
            d.srcAddrs = {b.insts[j - 1].addr};
            after[j - 1].push_back(std::move(d));
        }
        for (std::size_t i = 0; i < b.insts.size(); ++i) {
            const ir::Inst& in = b.insts[i];
            if (folded[i]) {
                for (Stmt& d : after[i]) out.lines.push_back(std::move(d));
                for (Stmt& d : pathAfter[bi][i]) out.lines.push_back(std::move(d));
                continue;
            }
            const ir::FrameKind k = frame.at(bi, i);
            if (k == ir::FrameKind::None) {
                Stmt s;
                s.text = ir::toString(f, bi, i, namer) + ";";
                s.srcAddrs = {in.addr};
                addSources(s, extra[i]);
                if (!callArgs[i].empty()) {
                    int highest = 0;
                    for (const auto& arg : callArgs[i]) highest = std::max(highest, arg.first);
                    std::string args;
                    for (int n = 0; n <= highest; ++n) {
                        std::string expr = kRegNames[kArgRegs[n]];  // not set up here: the register as it is
                        for (const auto& arg : callArgs[i]) {
                            if (arg.first != n) continue;
                            const std::string line = ir::toString(f, bi, arg.second, namer);
                            expr = line.substr(line.find(" = ") + 3);
                            addSources(s, {b.insts[arg.second].addr});
                        }
                        args += (n ? ", " : "") + expr;
                    }
                    s.text = s.text.substr(0, s.text.size() - 1) + "(" + args + ");";
                }
                const std::string& var = condVar[i].empty() ? pathVar[bi][i] : condVar[i];
                if (!var.empty()) {
                    const std::size_t open = s.text.find("(?");
                    const std::size_t close = open == std::string::npos ? open : s.text.find(')', open);
                    if (close != std::string::npos) s.text.replace(open, close - open + 1, "(" + var + ")");
                }
                out.lines.push_back(std::move(s));
                for (Stmt& d : after[i]) out.lines.push_back(std::move(d));
                for (Stmt& d : pathAfter[bi][i]) out.lines.push_back(std::move(d));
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
        // Nothing is said when the next block written is the one control falls into.
        const bool nextFollows = b.fallthrough && oi + 1 < order.size() && f.blocks[order[oi + 1]].start == *b.fallthrough;
        if (b.fallthrough && !nextFollows) {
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
