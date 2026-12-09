#include "ir.h"

#include <algorithm>
#include <cstdio>

namespace ir {

namespace {

const char* const kReg64[16] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
                                "r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15"};
const char* const kReg32[16] = {"eax",  "ecx",  "edx",  "ebx",  "esp",  "ebp",  "esi",  "edi",
                                "r8d",  "r9d",  "r10d", "r11d", "r12d", "r13d", "r14d", "r15d"};
const char* const kReg16[16] = {"ax",   "cx",   "dx",   "bx",   "sp",   "bp",   "si",   "di",
                                "r8w",  "r9w",  "r10w", "r11w", "r12w", "r13w", "r14w", "r15w"};
const char* const kReg8[16] = {"al",   "cl",   "dl",   "bl",   "spl",  "bpl",  "sil",  "dil",
                               "r8b",  "r9b",  "r10b", "r11b", "r12b", "r13b", "r14b", "r15b"};
const char* const kRegHigh8[4] = {"ah", "ch", "dh", "bh"};

std::string hex(std::uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "0x%llX", static_cast<unsigned long long>(v));
    return buf;
}

// Small values in decimal, larger ones in hex, negative ones with a minus sign.
std::string number(std::int64_t v) {
    const bool neg = v < 0;
    const std::uint64_t mag = neg ? 0 - static_cast<std::uint64_t>(v) : static_cast<std::uint64_t>(v);
    std::string s = mag < 10 ? std::to_string(mag) : hex(mag);
    return neg ? "-" + s : s;
}

std::string regName(std::uint8_t reg, std::uint8_t size, bool high8) {
    if (reg > 15) return "r?";
    if (high8 && reg < 4) return kRegHigh8[reg];
    switch (size) {
        case 1: return kReg8[reg];
        case 2: return kReg16[reg];
        case 4: return kReg32[reg];
        default: return kReg64[reg];
    }
}

const char* sizePrefix(std::uint8_t size) {
    switch (size) {
        case 1: return "u8";
        case 2: return "u16";
        case 4: return "u32";
        case 8: return "u64";
        case 16: return "u128";
        default: return "u?";
    }
}

std::string memText(const MemRef& m, std::uint8_t size, bool withSize) {
    std::string s;
    if (withSize) s += sizePrefix(size);
    s += '[';
    if (m.seg == Seg::Fs) s += "fs:";
    if (m.seg == Seg::Gs) s += "gs:";
    bool any = false;
    if (m.base >= 0) {
        s += kReg64[m.base & 15];
        any = true;
    }
    if (m.index >= 0) {
        if (any) s += " + ";
        s += kReg64[m.index & 15];
        if (m.scale != 1) s += "*" + std::to_string(m.scale);
        any = true;
    }
    if (!any) {
        s += hex(static_cast<std::uint64_t>(m.disp));  // absolute address
    } else if (m.disp != 0) {
        s += m.disp < 0 ? " - " : " + ";
        s += number(m.disp < 0 ? -m.disp : m.disp);
    }
    return s + ']';
}

bool sameVariable(const Operand& x, const Operand& y) {
    if (x.kind != y.kind) return false;
    if (x.kind == Operand::Kind::Reg) return x.reg == y.reg && x.size == y.size && x.high8 == y.high8;
    if (x.kind == Operand::Kind::Xmm) return x.reg == y.reg && x.size == y.size;
    if (x.kind == Operand::Kind::Temp) return x.temp == y.temp;
    return false;
}

// True if `inst` may change register `reg` (any width).
bool writesReg(const Inst& inst, std::uint8_t reg) {
    if (inst.op == Op::Asm && inst.text == "vzeroupper") return false;  // only touches vector registers
    if (inst.op == Op::Asm || inst.op == Op::Call) return true;
    if (inst.op == Op::Intrinsic && inst.dst.isNone()) return true;
    if (inst.op == Op::Store || inst.op == Op::Cmp || inst.op == Op::Test || inst.op == Op::Bt ||
        inst.op == Op::FCmp)
        return false;
    return inst.dst.kind == Operand::Kind::Reg && inst.dst.reg == reg;
}

std::string loc(std::uint64_t addr) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "loc_%llX", static_cast<unsigned long long>(addr));
    return buf;
}

std::string addressText(std::uint64_t addr, const Namer& namer) {
    if (namer) {
        std::string n = namer(addr);
        if (!n.empty()) return n;
    }
    return hex(addr);
}

}  // namespace

const char* toString(Op op) {
    switch (op) {
        case Op::Mov: return "mov";
        case Op::Load: return "load";
        case Op::Store: return "store";
        case Op::Lea: return "lea";
        case Op::Add: return "add";
        case Op::Sub: return "sub";
        case Op::Mul: return "mul";
        case Op::And: return "and";
        case Op::Or: return "or";
        case Op::Xor: return "xor";
        case Op::Shl: return "shl";
        case Op::Shr: return "shr";
        case Op::Sar: return "sar";
        case Op::Rol: return "rol";
        case Op::Ror: return "ror";
        case Op::Adc: return "adc";
        case Op::Sbb: return "sbb";
        case Op::SDiv: return "sdiv";
        case Op::UDiv: return "udiv";
        case Op::SRem: return "srem";
        case Op::URem: return "urem";
        case Op::Concat: return "concat";
        case Op::FAdd: return "fadd";
        case Op::FSub: return "fsub";
        case Op::FMul: return "fmul";
        case Op::FDiv: return "fdiv";
        case Op::FCmp: return "fcmp";
        case Op::MulHiU: return "mulhiu";
        case Op::MulHiS: return "mulhis";
        case Op::Neg: return "neg";
        case Op::Not: return "not";
        case Op::ZExt: return "zext";
        case Op::SExt: return "sext";
        case Op::Trunc: return "trunc";
        case Op::Cmp: return "cmp";
        case Op::Test: return "test";
        case Op::Bt: return "bt";
        case Op::SetCC: return "setcc";
        case Op::CMov: return "cmov";
        case Op::Jmp: return "jmp";
        case Op::Br: return "br";
        case Op::JmpInd: return "jmpind";
        case Op::Call: return "call";
        case Op::Ret: return "ret";
        case Op::Trap: return "trap";
        case Op::Nop: return "nop";
        case Op::Intrinsic: return "intrinsic";
        case Op::Asm: return "asm";
    }
    return "?";
}

const char* toString(Cond c) {
    switch (c) {
        case Cond::None: return "";
        case Cond::O: return "o";
        case Cond::NO: return "no";
        case Cond::B: return "b";
        case Cond::AE: return "ae";
        case Cond::E: return "e";
        case Cond::NE: return "ne";
        case Cond::BE: return "be";
        case Cond::A: return "a";
        case Cond::S: return "s";
        case Cond::NS: return "ns";
        case Cond::P: return "p";
        case Cond::NP: return "np";
        case Cond::L: return "l";
        case Cond::GE: return "ge";
        case Cond::LE: return "le";
        case Cond::G: return "g";
    }
    return "?";
}

std::string toString(const Operand& o) {
    switch (o.kind) {
        case Operand::Kind::None: return "";
        case Operand::Kind::Reg: return regName(o.reg, o.size, o.high8);
        case Operand::Kind::Imm: return number(o.imm);
        case Operand::Kind::Temp: return "t" + std::to_string(o.temp);
        case Operand::Kind::Mem: return memText(o.mem, o.size, true);
        case Operand::Kind::Xmm: return "xmm" + std::to_string(o.reg) + (o.size == 8 ? ".f64" : o.size == 4 ? ".f32" : "");
    }
    return "?";
}

std::string toString(const Condition& c) {
    const std::string r = toString(c.rhs);
    const std::string l = c.lhsPlusRhs ? "(" + toString(c.lhs) + " + " + r + ")" : toString(c.lhs);
    switch (c.rel) {
        case Rel::Eq: return l + " == " + r;
        case Rel::Ne: return l + " != " + r;
        case Rel::ULt: return l + " <u " + r;
        case Rel::UGe: return l + " >=u " + r;
        case Rel::ULe: return l + " <=u " + r;
        case Rel::UGt: return l + " >u " + r;
        case Rel::SLt: return l + " <s " + r;
        case Rel::SGe: return l + " >=s " + r;
        case Rel::SLe: return l + " <=s " + r;
        case Rel::SGt: return l + " >s " + r;
        case Rel::AndZero: return "(" + l + " & " + r + ") == 0";
        case Rel::AndNonZero: return "(" + l + " & " + r + ") != 0";
        case Rel::FEq: return l + " ==f " + r;
        case Rel::FNe: return l + " !=f " + r;
        case Rel::FLt: return l + " <f " + r;
        case Rel::FGe: return l + " >=f " + r;
        case Rel::FLe: return l + " <=f " + r;
        case Rel::FGt: return l + " >f " + r;
        case Rel::FUnordered: return "unordered(" + l + ", " + r + ")";
        case Rel::FOrdered: return "!unordered(" + l + ", " + r + ")";
        case Rel::BitSet: return "bit " + r + " of " + l + " is set";
        case Rel::BitClear: return "bit " + r + " of " + l + " is clear";
        case Rel::CmpxchgOk: return "cmpxchg succeeded";
        case Rel::CmpxchgFail: return "cmpxchg failed";
        case Rel::Always: return "true";
        case Rel::Never: return "false";
        case Rel::Unknown: return "?";
    }
    return "?";
}

std::size_t flagProducer(const Block& block, std::size_t index) {
    // inc / dec (the only add / sub with ZeroSign) leave CF alone: for a condition that reads only
    // CF the producer is the instruction before them.
    const Cond c = block.insts[index].cond;
    const bool onlyCarry = c == Cond::B || c == Cond::AE;
    std::size_t j = index;
    while (j > 0) {
        const Inst& q = block.insts[j - 1];
        const bool transparent = q.flags == FlagEffect::None ||
                                 (onlyCarry && q.flags == FlagEffect::ZeroSign && (q.op == Op::Add || q.op == Op::Sub));
        if (!transparent) return j - 1;
        --j;
    }
    return kNoProducer;
}

Condition resolveCondition(const Block& block, std::size_t index) {
    Condition unknown;
    if (index >= block.insts.size()) return unknown;
    const Cond cond = block.insts[index].cond;

    // The nearest earlier instruction that sets the flags the condition reads.
    const std::size_t j = flagProducer(block, index);
    if (j == kNoProducer) return unknown;  // flags come from another block
    const Inst& p = block.insts[j];

    // cmpxchg sets ZF when it stored: "equal" says whether the exchange happened.
    if (p.op == Op::Intrinsic && (p.text == "cmpxchg" || p.text == "lock cmpxchg") && p.a.kind == Operand::Kind::Mem) {
        Condition c;
        if (cond == Cond::E) c.rel = Rel::CmpxchgOk;
        else if (cond == Cond::NE) c.rel = Rel::CmpxchgFail;
        return c;
    }

    // The operands the condition will be written in terms of.
    Operand lhs, rhs = Operand::makeImm(0, 0);
    enum class Shape { Compare, Zero, TestAnd, BitTest, FloatCompare } shape = Shape::Zero;
    switch (p.flags) {
        case FlagEffect::Compare:
            lhs = p.a;
            rhs = p.b;
            shape = Shape::Compare;
            break;
        case FlagEffect::Test:
            lhs = p.a;
            rhs = p.b;
            shape = sameVariable(p.a, p.b) ? Shape::Zero : Shape::TestAnd;
            break;
        case FlagEffect::FCompare:
            lhs = p.a;
            rhs = p.b;
            shape = Shape::FloatCompare;
            break;
        case FlagEffect::Bit:
            lhs = p.a;
            rhs = p.b;
            shape = Shape::BitTest;
            break;
        case FlagEffect::Logic:
        case FlagEffect::Result:
        case FlagEffect::ZeroSign:
            lhs = p.dst;
            shape = Shape::Zero;
            break;
        case FlagEffect::Clobber:
            // bsf / bsr set ZF when the source was zero (and leave dst alone).
            if (p.op == Op::Intrinsic && (p.text == "bsf" || p.text == "bsr") && (cond == Cond::E || cond == Cond::NE) &&
                !sameVariable(p.dst, p.a)) {
                lhs = p.a;
                shape = Shape::Zero;
                break;
            }
            return unknown;
        default:
            return unknown;
    }
    if (shape == Shape::Zero) rhs = Operand::makeImm(0, lhs.size);

    // add / sub also set CF and OF: a sub is a compare of the old value with b, an add carries when
    // the result is smaller than b. Besides ZF / SF (written against zero above) these conditions
    // need that.
    bool plusRhs = false;
    if (p.flags == FlagEffect::Result && shape == Shape::Zero && (p.op == Op::Sub || p.op == Op::Add) &&
        !sameVariable(p.dst, p.b) && cond != Cond::E && cond != Cond::NE && cond != Cond::S && cond != Cond::NS) {
        if (p.op == Op::Sub) {
            // Old value: `a`, or the result plus b when the result replaced it.
            const bool inPlace = sameVariable(p.dst, p.a);
            lhs = inPlace ? p.dst : p.a;
            plusRhs = inPlace;
            rhs = p.b;
            shape = Shape::Compare;
        } else if (cond == Cond::B || cond == Cond::AE) {
            lhs = p.dst;
            rhs = p.b;
            shape = Shape::Compare;
        }
    }
    // The operands must still hold the values the flags were computed from.
    for (const Operand* o : {&lhs, &rhs}) {
        if (o->kind == Operand::Kind::Xmm) {
            for (std::size_t k = j + 1; k < index; ++k) {
                const Inst& q = block.insts[k];
                if (q.dst.kind == Operand::Kind::Xmm && q.dst.reg == o->reg) return unknown;
            }
        }
        if (o->kind != Operand::Kind::Reg) continue;
        for (std::size_t k = j + 1; k < index; ++k)
            if (writesReg(block.insts[k], o->reg)) return unknown;
    }

    auto make = [&](Rel rel) {
        Condition c;
        c.rel = rel;
        c.lhs = lhs;
        c.rhs = rhs;
        c.lhsPlusRhs = plusRhs;
        return c;
    };
    auto fixed = [&](Rel rel) {
        Condition c;
        c.rel = rel;
        return c;
    };

    switch (shape) {
        case Shape::Compare:
            switch (cond) {
                case Cond::E: return make(Rel::Eq);
                case Cond::NE: return make(Rel::Ne);
                case Cond::B: return make(Rel::ULt);
                case Cond::AE: return make(Rel::UGe);
                case Cond::BE: return make(Rel::ULe);
                case Cond::A: return make(Rel::UGt);
                case Cond::L: return make(Rel::SLt);
                case Cond::GE: return make(Rel::SGe);
                case Cond::LE: return make(Rel::SLe);
                case Cond::G: return make(Rel::SGt);
                // Against zero SF is the sign of the left side and OF is clear.
                case Cond::S:
                    if (rhs.kind == Operand::Kind::Imm && rhs.imm == 0) return make(Rel::SLt);
                    return unknown;
                case Cond::NS:
                    if (rhs.kind == Operand::Kind::Imm && rhs.imm == 0) return make(Rel::SGe);
                    return unknown;
                default: return unknown;
            }
        case Shape::FloatCompare:
            switch (cond) {
                case Cond::E: return make(Rel::FEq);
                case Cond::NE: return make(Rel::FNe);
                case Cond::B: return make(Rel::FLt);
                case Cond::AE: return make(Rel::FGe);
                case Cond::BE: return make(Rel::FLe);
                case Cond::A: return make(Rel::FGt);
                case Cond::P: return make(Rel::FUnordered);
                case Cond::NP: return make(Rel::FOrdered);
                default: return unknown;
            }
        case Shape::BitTest:
            if (cond == Cond::B) return make(Rel::BitSet);
            if (cond == Cond::AE) return make(Rel::BitClear);
            return unknown;
        case Shape::TestAnd:
            // CF = 0: below-or-equal is ZF, above its negation.
            if (cond == Cond::E || cond == Cond::BE) return make(Rel::AndZero);
            if (cond == Cond::NE || cond == Cond::A) return make(Rel::AndNonZero);
            if (cond == Cond::B) return fixed(Rel::Never);
            if (cond == Cond::AE) return fixed(Rel::Always);
            return unknown;
        case Shape::Zero: {
            // "lhs vs 0". Test and logic ops have CF = OF = 0, so every condition is expressible;
            // add/sub-style results only guarantee ZF and SF.
            switch (cond) {
                case Cond::E: return make(Rel::Eq);
                case Cond::NE: return make(Rel::Ne);
                case Cond::S: return make(Rel::SLt);
                case Cond::NS: return make(Rel::SGe);
                default: break;
            }
            if (p.flags == FlagEffect::Result || p.flags == FlagEffect::ZeroSign) return unknown;
            switch (cond) {
                case Cond::L: return make(Rel::SLt);
                case Cond::GE: return make(Rel::SGe);
                case Cond::LE: return make(Rel::SLe);
                case Cond::G: return make(Rel::SGt);
                case Cond::B: return fixed(Rel::Never);
                case Cond::AE: return fixed(Rel::Always);
                case Cond::BE: return make(Rel::Eq);
                case Cond::A: return make(Rel::Ne);
                default: return unknown;
            }
        }
    }
    return unknown;
}

namespace {

bool sameOperand(const Operand& x, const Operand& y) {
    if (x.kind != y.kind || x.size != y.size) return false;
    switch (x.kind) {
        case Operand::Kind::None: return true;
        case Operand::Kind::Reg: return x.reg == y.reg && x.high8 == y.high8;
        case Operand::Kind::Xmm: return x.reg == y.reg;
        case Operand::Kind::Temp: return x.temp == y.temp;
        case Operand::Kind::Imm: return x.imm == y.imm;
        case Operand::Kind::Mem:
            return x.mem.base == y.mem.base && x.mem.index == y.mem.index && x.mem.scale == y.mem.scale &&
                   x.mem.seg == y.mem.seg && x.mem.disp == y.mem.disp;
    }
    return false;
}

// Resolves the condition `cond` for a consumer that follows `tail`, which in turn follows the
// start of block `cur`, whose flags come from before the block: every way into `cur` must give
// the same comparison. `budget` bounds the work.
struct EntryResolver {
    const Function& f;
    int budget = 300;
    std::vector<bool> onPath;

    EntryResolver(const Function& fn) : f(fn), onPath(fn.blocks.size(), false) {}

    Condition resolve(std::size_t cur, const std::vector<Inst>& tail, Cond cond, int depth) {
        const Condition unknown;
        if (f.blocks[cur].start == f.entry || depth > 8) return unknown;
        std::vector<std::size_t> preds;
        for (std::size_t x = 0; x < f.blocks.size(); ++x) {
            const Block& xb = f.blocks[x];
            if (xb.fallthrough && *xb.fallthrough == f.blocks[cur].start) preds.push_back(x);
            for (const Inst& in : xb.insts)
                if ((in.op == Op::Br || (in.op == Op::Jmp && !in.external)) && in.target == f.blocks[cur].start)
                    preds.push_back(x);
        }
        if (preds.empty()) return unknown;
        std::sort(preds.begin(), preds.end());
        preds.erase(std::unique(preds.begin(), preds.end()), preds.end());

        onPath[cur] = true;
        Condition result;
        bool first = true, ok = true;
        for (const std::size_t pi : preds) {
            if (--budget < 0) { ok = false; break; }
            const Block& p = f.blocks[pi];
            std::vector<Inst> seq = p.insts;
            seq.insert(seq.end(), tail.begin(), tail.end());
            Inst consumer;
            consumer.op = Op::Br;
            consumer.cond = cond;
            seq.push_back(consumer);
            Condition c;
            const bool writer = std::any_of(p.insts.begin(), p.insts.end(),
                                            [](const Inst& in) { return in.flags != FlagEffect::None; });
            if (writer) {
                Block merged;
                merged.insts = std::move(seq);
                c = resolveCondition(merged, merged.insts.size() - 1);
            } else if (!onPath[pi]) {
                seq.pop_back();
                c = resolve(pi, seq, cond, depth + 1);
            }
            if (c.rel == Rel::Unknown) { ok = false; break; }
            if (first) {
                result = c;
                first = false;
            } else if (c.rel != result.rel || !sameOperand(c.lhs, result.lhs) || !sameOperand(c.rhs, result.rhs)) {
                ok = false;
                break;
            }
        }
        onPath[cur] = false;
        return ok ? result : unknown;
    }
};

}  // namespace

Condition resolveCondition(const Function& f, std::size_t bi, std::size_t index) {
    const Block& b = f.blocks[bi];
    const Condition local = resolveCondition(b, index);
    if (local.rel != Rel::Unknown) return local;
    // Only a consumer whose flags come from before the block can be helped.
    for (std::size_t k = 0; k < index; ++k)
        if (b.insts[k].flags != FlagEffect::None) return local;
    for (const Block& x : f.blocks)
        if (!x.insts.empty() && x.insts.back().op == Op::JmpInd) return local;  // any block may be a target
    const std::vector<Inst> tail(b.insts.begin(), b.insts.begin() + static_cast<std::ptrdiff_t>(index));
    EntryResolver r(f);
    return r.resolve(bi, tail, b.insts[index].cond, 0);
}

namespace {

// Collects the last flag producer of every path into block `cur` (see resolveConditionPaths).
struct PathCollector {
    const Function& f;
    Inst consumer;
    int budget = 300;
    std::vector<bool> onPath;
    std::vector<FlagPath> found;

    PathCollector(const Function& fn, Cond cond) : f(fn), onPath(fn.blocks.size(), false) {
        consumer.op = Op::Br;
        consumer.cond = cond;
    }

    bool walk(std::size_t cur, int depth) {
        if (f.blocks[cur].start == f.entry || depth > 8) return false;
        std::vector<std::size_t> preds;
        for (std::size_t x = 0; x < f.blocks.size(); ++x) {
            const Block& xb = f.blocks[x];
            if (xb.fallthrough && *xb.fallthrough == f.blocks[cur].start) preds.push_back(x);
            for (const Inst& in : xb.insts)
                if ((in.op == Op::Br || (in.op == Op::Jmp && !in.external)) && in.target == f.blocks[cur].start)
                    preds.push_back(x);
        }
        if (preds.empty()) return false;
        std::sort(preds.begin(), preds.end());
        preds.erase(std::unique(preds.begin(), preds.end()), preds.end());

        onPath[cur] = true;
        bool ok = true;
        for (const std::size_t pi : preds) {
            if (--budget < 0) { ok = false; break; }
            const Block& p = f.blocks[pi];
            Block probe;
            probe.insts = p.insts;
            probe.insts.push_back(consumer);
            const std::size_t prod = flagProducer(probe, p.insts.size());
            if (prod != kNoProducer) {
                const std::size_t j = prod + 1;
                Block pair;
                pair.insts = {p.insts[j - 1], consumer};
                const Condition c = resolveCondition(pair, 1);
                if (c.rel == Rel::Unknown) { ok = false; break; }
                const bool seen = std::any_of(found.begin(), found.end(), [&](const FlagPath& fp) {
                    return fp.block == pi && fp.inst == j - 1;
                });
                if (!seen) found.push_back({pi, j - 1, c});
            } else if (onPath[pi] || !walk(pi, depth + 1)) {
                ok = false;
                break;
            }
        }
        onPath[cur] = false;
        return ok;
    }
};

}  // namespace

std::vector<FlagPath> resolveConditionPaths(const Function& f, std::size_t bi, std::size_t index) {
    const Block& b = f.blocks[bi];
    for (std::size_t k = 0; k < index; ++k)
        if (b.insts[k].flags != FlagEffect::None) return {};
    for (const Block& x : f.blocks)
        if (!x.insts.empty() && x.insts.back().op == Op::JmpInd) return {};
    PathCollector pc(f, b.insts[index].cond);
    if (!pc.walk(bi, 0)) return {};
    return std::move(pc.found);
}

namespace {
std::string lineText(const Block& block, std::size_t index, const Namer& namer, const Function* f, std::size_t bi) {
    const Inst& in = block.insts[index];
    const std::string d = toString(in.dst), a = toString(in.a), b = toString(in.b);

    auto binary = [&](const char* sym) {
        if (sameVariable(in.dst, in.a)) return d + ' ' + sym + "= " + b;
        return d + " = " + a + ' ' + sym + ' ' + b;
    };
    auto jumpTarget = [&] { return in.external ? addressText(in.target, namer) : loc(in.target); };

    switch (in.op) {
        case Op::Mov:
        case Op::Load:
        case Op::Store: return d + " = " + a;
        case Op::Lea: return d + " = &" + memText(in.a.mem, in.a.size, false);
        case Op::Add: return binary("+");
        case Op::Sub: return binary("-");
        case Op::Mul: return binary("*");
        case Op::And: return binary("&");
        case Op::Or: return binary("|");
        case Op::Xor: return binary("^");
        case Op::Shl: return binary("<<");
        case Op::Shr: return binary(">>");
        case Op::Sar: return binary(">>s");
        case Op::Concat: return d + " = " + a + ":" + b;
        case Op::FAdd: return binary("+");
        case Op::FSub: return binary("-");
        case Op::FMul: return binary("*");
        case Op::FDiv: return binary("/");
        case Op::MulHiU: return d + " = mulhi_u(" + a + ", " + b + ")";
        case Op::MulHiS: return d + " = mulhi_s(" + a + ", " + b + ")";
        case Op::Rol: return d + " = rol(" + a + ", " + b + ")";
        case Op::Ror: return d + " = ror(" + a + ", " + b + ")";
        case Op::Adc: return d + " = adc(" + a + ", " + b + ")";
        case Op::Sbb: return d + " = sbb(" + a + ", " + b + ")";
        case Op::SDiv: return binary("/s");
        case Op::UDiv: return binary("/u");
        case Op::SRem: return binary("%s");
        case Op::URem: return binary("%u");
        case Op::Neg: return d + " = -" + a;
        case Op::Not: return d + " = ~" + a;
        case Op::ZExt: return d + " = zext(" + a + ")";
        case Op::SExt: return d + " = sext(" + a + ")";
        case Op::Trunc: return d + " = trunc(" + a + ")";
        case Op::Cmp: return "cmp " + a + ", " + b;
        case Op::Test: return "test " + a + ", " + b;
        case Op::Bt: return "bt " + a + ", " + b;
        case Op::FCmp: return "fcmp " + a + ", " + b;
        case Op::SetCC: {
            const Condition c = (f ? resolveCondition(*f, bi, index) : resolveCondition(block, index));
            return d + " = (" + (c.rel == Rel::Unknown ? std::string("?") + toString(in.cond) : toString(c)) + ")";
        }
        case Op::CMov: {
            const Condition c = (f ? resolveCondition(*f, bi, index) : resolveCondition(block, index));
            return "if (" + (c.rel == Rel::Unknown ? std::string("?") + toString(in.cond) : toString(c)) + ") " + d +
                   " = " + a;
        }
        case Op::Jmp: return (in.external ? "tailcall " : "goto ") + jumpTarget();
        case Op::Br: {
            const Condition c = (f ? resolveCondition(*f, bi, index) : resolveCondition(block, index));
            return "if (" + (c.rel == Rel::Unknown ? std::string("?") + toString(in.cond) : toString(c)) +
                   ") goto " + jumpTarget();
        }
        case Op::JmpInd: return "goto *" + a;
        case Op::Call: return "call " + (in.a.kind == Operand::Kind::Imm
                                             ? addressText(static_cast<std::uint64_t>(in.a.imm), namer)
                                             : a);
        case Op::Ret: return "return";
        case Op::Trap: return "trap";
        case Op::Nop: return "nop";
        case Op::Intrinsic: {
            std::string name = in.text;
            std::replace(name.begin(), name.end(), ' ', '_');
            std::string args = a;
            if (!b.empty()) args += (args.empty() ? "" : ", ") + b;
            return (d.empty() ? "" : d + " = ") + name + "(" + args + ")";
        }
        case Op::Asm:
            return "asm { " + in.text + " }" + (in.raw.empty() ? std::string() : "  // " + in.raw);
    }
    return "?";
}
}  // namespace

std::string toString(const Block& block, std::size_t index, const Namer& namer) {
    return lineText(block, index, namer, nullptr, 0);
}

std::string toString(const Function& f, std::size_t bi, std::size_t index, const Namer& namer) {
    return lineText(f.blocks[bi], index, namer, &f, bi);
}

std::string toString(const Function& f, const Namer& namer) {
    std::string out = (f.name.empty() ? "function" : f.name) + " @ " + hex(f.entry) + "\n";
    {
        static const char* const kRegs[4] = {"rcx", "rdx", "r8", "r9"};
        int highest = -1;
        for (int i = 0; i < 4; ++i)
            if (f.signature.regArgs >> i & 1) highest = i;
        if (!f.signature.stackArgs.empty()) highest = 3;  // a stack argument means all four registers are taken
        std::string args;
        for (int i = 0; i <= highest; ++i) {
            if (!args.empty()) args += ' ';
            args += kRegs[i];
            if (!(f.signature.regArgs >> i & 1)) args += "(unused)";
        }
        for (const std::int64_t off : f.signature.stackArgs) {
            if (!args.empty()) args += ' ';
            args += "[entry_rsp+" + hex(static_cast<std::uint64_t>(off)) + "]";
        }
        out += "; args: " + (args.empty() ? std::string("none") : args) + "\n";
    }
    for (const Block& b : f.blocks) {
        out += loc(b.start) + ":\n";
        for (std::size_t i = 0; i < b.insts.size(); ++i) {
            char addr[24];
            std::snprintf(addr, sizeof addr, "  %llX   ", static_cast<unsigned long long>(b.insts[i].addr));
            out += addr + toString(f, static_cast<std::size_t>(&b - f.blocks.data()), i, namer) + "\n";
        }
        if (b.fallthrough) {
            const bool br = !b.insts.empty() && b.insts.back().op == Op::Br;
            out += std::string("  ") + (br ? "else goto " : "(falls into ") + loc(*b.fallthrough) + (br ? "" : ")") + "\n";
        }
        out += "\n";
    }
    if (f.nextEntry) {
        const std::string name = namer ? namer(f.nextEntry) : std::string();
        out += "; next sub: " + (name.empty() ? std::string("?") : name) + " @ " + hex(f.nextEntry) + "\n";
    }
    return out;
}

}  // namespace ir
