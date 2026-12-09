#include "lifter.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <vector>

#include <Zydis/Zydis.h>

#include "analysis.h"
#include "disassembly.h"

namespace {

using ir::Block;
using ir::Cond;
using ir::FlagEffect;
using ir::Inst;
using ir::MemRef;
using ir::Op;
using ir::Operand;
using ir::Seg;

constexpr std::uint8_t kRsp = 4, kRbp = 5;

std::int64_t signExtend(std::uint64_t v, unsigned size) {
    if (size >= 8 || size == 0) return static_cast<std::int64_t>(v);
    const unsigned bits = size * 8;
    const std::uint64_t mask = (std::uint64_t{1} << bits) - 1;
    v &= mask;
    if (v & (std::uint64_t{1} << (bits - 1))) v |= ~mask;
    return static_cast<std::int64_t>(v);
}

// The condition of a jcc / setcc / cmovcc mnemonic, Cond::None for anything else.
Cond condOf(ZydisMnemonic m) {
#define COND(suffix, cond)                      \
    case ZYDIS_MNEMONIC_J##suffix:              \
    case ZYDIS_MNEMONIC_SET##suffix:            \
    case ZYDIS_MNEMONIC_CMOV##suffix: return Cond::cond;
    switch (m) {
        COND(O, O)
        COND(NO, NO)
        COND(B, B)
        COND(NB, AE)
        COND(Z, E)
        COND(NZ, NE)
        COND(BE, BE)
        COND(NBE, A)
        COND(S, S)
        COND(NS, NS)
        COND(P, P)
        COND(NP, NP)
        COND(L, L)
        COND(NL, GE)
        COND(LE, LE)
        COND(NLE, G)
        default: return Cond::None;
    }
#undef COND
}

// Translates one machine instruction. Returns false (and the caller discards `out`) if the
// instruction uses something that is not modelled.
class Lowerer {
public:
    // `before`: the IR of the block so far, which lets a division check where rdx came from.
    Lowerer(const ZydisDecodedInstruction& insn, const ZydisDecodedOperand* ops, std::uint64_t va, ir::Function& fn,
            std::function<bool(std::uint64_t)> isExternal, const std::vector<Inst>* before = nullptr)
        : insn_(insn), ops_(ops), va_(va), fn_(fn), isExternal_(std::move(isExternal)), before_(before) {}

    std::vector<Inst> out;

    bool lower();

private:
    Inst& add(Op op, Operand dst = {}, Operand a = {}, Operand b = {}, FlagEffect flags = FlagEffect::None) {
        Inst in;
        in.op = op;
        in.dst = dst;
        in.a = a;
        in.b = b;
        in.flags = flags;
        in.addr = va_;
        out.push_back(std::move(in));
        return out.back();
    }

    Operand temp(unsigned size) { return Operand::makeTemp(fn_.tempCount++, static_cast<std::uint8_t>(size)); }

    // Memory operands are read into a temporary first; anything else is used as it is.
    Operand val(const Operand& o) {
        if (o.kind != Operand::Kind::Mem) return o;
        Operand t = temp(o.size);
        add(Op::Load, t, o);
        return t;
    }

    bool convReg(ZydisRegister r, Operand& o) const;
    bool convMem(const ZydisDecodedOperand& zo, Operand& o) const;
    bool conv(const ZydisDecodedOperand& zo, unsigned effSize, Operand& o) const;
    bool directTarget(const ZydisDecodedOperand& zo, std::uint64_t& target) const;

    bool lowerAlu(Op op, FlagEffect flags);
    bool lowerUnary(Op op, FlagEffect flags);
    bool lowerShift(Op op);
    bool lowerExtend(Op op);
    bool lowerBitTest(Op op);
    bool lowerExchange();
    bool lowerVectorMove();
    bool lowerBt();
    bool lowerByteShift(Op op);
    bool lowerShiftNoFlags(Op op);
    bool lowerScalarFloat(Op op, unsigned size);
    bool lowerScalarMove(unsigned size);
    bool lowerXmmGpr(unsigned size);
    bool lowerFloatCompare(unsigned size);
    bool lowerBitScan(const char* name);
    bool lowerWideMultiply(Op high);
    bool intrinsic(const char* name, Operand dst = {}, Operand a = {}, Operand b = {});
    bool lowerBranch(bool isCall);
    bool lowerDivide(Op quotient, Op remainder);
    bool signToRdx(unsigned size);
    bool extendAccumulator(unsigned size);

    static Operand rsp() { return Operand::makeReg(kRsp, 8); }
    static Operand stackTop() {
        MemRef m;
        m.base = kRsp;
        return Operand::makeMem(m, 8);
    }

    const ZydisDecodedInstruction& insn_;
    const ZydisDecodedOperand* ops_;
    std::uint64_t va_;
    ir::Function& fn_;
    std::function<bool(std::uint64_t)> isExternal_;
    const std::vector<Inst>* before_;

    bool highHalfIsExtension(bool isSigned, unsigned size) const;
};

bool Lowerer::convReg(ZydisRegister r, Operand& o) const {
    switch (ZydisRegisterGetClass(r)) {
        case ZYDIS_REGCLASS_GPR8:
            if (r >= ZYDIS_REGISTER_AH && r <= ZYDIS_REGISTER_BH) {
                o = Operand::makeReg(static_cast<std::uint8_t>(r - ZYDIS_REGISTER_AH), 1, true);
                return true;
            }
            {
                // Zydis lists the byte registers as al cl dl bl ah ch dh bh spl bpl sil dil r8b ..., so
                // from spl on the position is 4 more than the register number the hardware uses.
                const int pos = static_cast<int>(r - ZYDIS_REGISTER_AL);
                o = Operand::makeReg(static_cast<std::uint8_t>(pos >= 8 ? pos - 4 : pos), 1);
                return true;
            }
        case ZYDIS_REGCLASS_GPR16:
            o = Operand::makeReg(static_cast<std::uint8_t>(ZydisRegisterGetId(r)), 2);
            return true;
        case ZYDIS_REGCLASS_GPR32:
            o = Operand::makeReg(static_cast<std::uint8_t>(ZydisRegisterGetId(r)), 4);
            return true;
        case ZYDIS_REGCLASS_GPR64:
            o = Operand::makeReg(static_cast<std::uint8_t>(ZydisRegisterGetId(r)), 8);
            return true;
        case ZYDIS_REGCLASS_XMM:
            o = Operand::makeXmm(static_cast<std::uint8_t>(ZydisRegisterGetId(r)));
            return true;
        default:
            return false;  // x87, segment, control registers, ymm, ...
    }
}

bool Lowerer::convMem(const ZydisDecodedOperand& zo, Operand& o) const {
    if (zo.mem.type != ZYDIS_MEMOP_TYPE_MEM && zo.mem.type != ZYDIS_MEMOP_TYPE_AGEN) return false;
    MemRef m;
    if (zo.mem.base == ZYDIS_REGISTER_RIP) {
        ZyanU64 absolute = 0;
        if (!ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&insn_, &zo, va_, &absolute))) return false;
        m.disp = static_cast<std::int64_t>(absolute);
    } else {
        if (zo.mem.base != ZYDIS_REGISTER_NONE) {
            if (ZydisRegisterGetClass(zo.mem.base) != ZYDIS_REGCLASS_GPR64) return false;
            m.base = static_cast<std::int8_t>(ZydisRegisterGetId(zo.mem.base));
        }
        if (zo.mem.index != ZYDIS_REGISTER_NONE) {
            if (ZydisRegisterGetClass(zo.mem.index) != ZYDIS_REGCLASS_GPR64) return false;
            m.index = static_cast<std::int8_t>(ZydisRegisterGetId(zo.mem.index));
            m.scale = zo.mem.scale ? zo.mem.scale : 1;
        }
        if (zo.mem.disp.has_displacement) m.disp = zo.mem.disp.value;
    }
    if (zo.mem.segment == ZYDIS_REGISTER_FS) m.seg = Seg::Fs;
    if (zo.mem.segment == ZYDIS_REGISTER_GS) m.seg = Seg::Gs;
    o = Operand::makeMem(m, static_cast<std::uint8_t>(zo.size / 8));
    return true;
}

bool Lowerer::conv(const ZydisDecodedOperand& zo, unsigned effSize, Operand& o) const {
    switch (zo.type) {
        case ZYDIS_OPERAND_TYPE_REGISTER: return convReg(zo.reg.value, o);
        case ZYDIS_OPERAND_TYPE_IMMEDIATE:
            o = Operand::makeImm(signExtend(zo.imm.value.u, effSize), static_cast<std::uint8_t>(effSize));
            return true;
        case ZYDIS_OPERAND_TYPE_MEMORY: return convMem(zo, o);
        default: return false;
    }
}

bool Lowerer::directTarget(const ZydisDecodedOperand& zo, std::uint64_t& target) const {
    if (zo.type != ZYDIS_OPERAND_TYPE_IMMEDIATE || !zo.imm.is_relative) return false;
    ZyanU64 t = 0;
    if (!ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&insn_, &zo, va_, &t))) return false;
    target = t;
    return true;
}

// add / sub / and / or / xor: dst = dst op src
bool Lowerer::lowerAlu(Op op, FlagEffect flags) {
    const unsigned sz = ops_[0].size / 8;
    Operand d, s;
    if (!conv(ops_[0], sz, d) || !conv(ops_[1], sz, s)) return false;
    s = val(s);
    if (d.kind == Operand::Kind::Reg) {
        const bool zeroIdiom = (op == Op::Xor || op == Op::Sub) && s.kind == Operand::Kind::Reg && s.reg == d.reg &&
                               s.size == d.size && s.high8 == d.high8;
        if (zeroIdiom)
            add(Op::Mov, d, Operand::makeImm(0, static_cast<std::uint8_t>(sz)), {}, FlagEffect::Logic);
        else
            add(op, d, d, s, flags);
    } else if (d.kind == Operand::Kind::Mem) {
        const Operand t = val(d);
        add(op, t, t, s, flags);
        add(Op::Store, d, t);
    } else {
        return false;
    }
    return true;
}

// inc / dec / neg / not: one operand, read and written.
bool Lowerer::lowerUnary(Op op, FlagEffect flags) {
    const unsigned sz = ops_[0].size / 8;
    Operand d;
    if (!conv(ops_[0], sz, d)) return false;
    const bool step = op == Op::Add || op == Op::Sub;  // inc / dec
    const Operand one = Operand::makeImm(1, static_cast<std::uint8_t>(sz));
    auto emit = [&](const Operand& v) {
        if (step) add(op, v, v, one, flags);
        else add(op, v, v, {}, flags);
    };
    if (d.kind == Operand::Kind::Reg) {
        emit(d);
    } else if (d.kind == Operand::Kind::Mem) {
        const Operand t = val(d);
        emit(t);
        add(Op::Store, d, t);
    } else {
        return false;
    }
    return true;
}

bool Lowerer::lowerShift(Op op) {
    const unsigned sz = ops_[0].size / 8;
    Operand d, count;
    if (!conv(ops_[0], sz, d) || !conv(ops_[1], 1, count)) return false;
    // A shift by a non-zero constant sets ZF and SF from the result; by cl it may leave the flags alone.
    const bool constCount = count.kind == Operand::Kind::Imm && (count.imm & (sz == 8 ? 63 : 31)) != 0;
    const FlagEffect flags = constCount ? FlagEffect::ZeroSign : FlagEffect::Clobber;
    if (d.kind == Operand::Kind::Reg) {
        add(op, d, d, count, flags);
    } else if (d.kind == Operand::Kind::Mem) {
        const Operand t = val(d);
        add(op, t, t, count, flags);
        add(Op::Store, d, t);
    } else {
        return false;
    }
    return true;
}

// movzx / movsx / movsxd
bool Lowerer::lowerExtend(Op op) {
    Operand d, s;
    if (!conv(ops_[0], ops_[0].size / 8, d) || !conv(ops_[1], ops_[1].size / 8, s)) return false;
    if (d.kind != Operand::Kind::Reg) return false;
    s = val(s);
    add(s.size == d.size ? Op::Mov : op, d, s);
    return true;
}

// btr / bts / btc with an immediate bit: clear / set / flip that bit. (CF, the old bit, is not modelled.)
bool Lowerer::lowerBitTest(Op op) {
    const unsigned sz = ops_[0].size / 8;
    if (sz != 2 && sz != 4 && sz != 8) return false;
    Operand d;
    if (!conv(ops_[0], sz, d)) return false;
    const auto size8 = static_cast<std::uint8_t>(sz);
    // CF is the old value of the bit: test a copy taken before the change (the change leaves the flags alone here).
    auto testOld = [&](const Operand& old, const Operand& bitNumber) {
        add(Op::Bt, {}, old, bitNumber, FlagEffect::Bit);
    };
    if (ops_[1].type != ZYDIS_OPERAND_TYPE_IMMEDIATE) {
        // Bit number in a register: the mask is 1 << count, which shl takes modulo the width.
        Operand c;
        if (!conv(ops_[1], sz, c) || c.kind != Operand::Kind::Reg) return false;
        if (d.kind == Operand::Kind::Mem) {  // a bit string that can reach beyond [m]
            Inst& in = add(Op::Intrinsic, {}, d, c, FlagEffect::Clobber);
            in.text = op == Op::And ? "btr" : op == Op::Or ? "bts" : "btc";
            return true;
        }
        if (d.kind != Operand::Kind::Reg) return false;
        const Operand old = temp(sz);
        add(Op::Mov, old, d);
        testOld(old, c);
        const Operand m = temp(sz);
        add(Op::Mov, m, Operand::makeImm(1, size8));
        add(Op::Shl, m, m, c);
        if (op == Op::And) add(Op::Not, m, m);
        add(op, d, d, m);
        return true;
    }
    const std::uint64_t bit = std::uint64_t{1} << (ops_[1].imm.value.u % (sz * 8));
    const Operand mask = Operand::makeImm(signExtend(op == Op::And ? ~bit : bit, sz), size8);
    const Operand number = Operand::makeImm(static_cast<std::int64_t>(ops_[1].imm.value.u % (sz * 8)), 1);
    if (d.kind == Operand::Kind::Reg) {
        const Operand old = temp(sz);
        add(Op::Mov, old, d);
        testOld(old, number);
        add(op, d, d, mask);
    } else if (d.kind == Operand::Kind::Mem) {
        const Operand t = val(d);
        testOld(t, number);
        const Operand u = temp(sz);
        add(op, u, t, mask);
        add(Op::Store, d, u);
    } else {
        return false;
    }
    return true;
}

// xchg: swaps through a temporary. (With a memory operand the swap is atomic in the machine code; that is lost.)
bool Lowerer::lowerExchange() {
    const unsigned sz = ops_[0].size / 8;
    Operand x, y;
    if (!conv(ops_[0], sz, x) || !conv(ops_[1], sz, y)) return false;
    if (x.kind == Operand::Kind::Mem) std::swap(x, y);  // x is now the register
    if (x.kind != Operand::Kind::Reg) return false;
    const Operand t = temp(sz);
    if (y.kind == Operand::Kind::Mem) {
        add(Op::Load, t, y);
        add(Op::Store, y, x);
    } else if (y.kind == Operand::Kind::Reg) {
        add(Op::Mov, t, y);
        add(Op::Mov, y, x);
    } else {
        return false;
    }
    add(Op::Mov, x, t);
    return true;
}

// movups / movaps / movdqu / movdqa between xmm registers and memory, xorps / pxor of a register with itself.
bool Lowerer::lowerVectorMove() {
    Operand d, s;
    if (!conv(ops_[0], 16, d) || !conv(ops_[1], 16, s)) return false;
    const ZydisMnemonic m = insn_.mnemonic;
    if (m == ZYDIS_MNEMONIC_XORPS || m == ZYDIS_MNEMONIC_XORPD || m == ZYDIS_MNEMONIC_PXOR ||
        m == ZYDIS_MNEMONIC_ANDPS || m == ZYDIS_MNEMONIC_ANDPD || m == ZYDIS_MNEMONIC_PAND ||
        m == ZYDIS_MNEMONIC_ORPS || m == ZYDIS_MNEMONIC_ORPD || m == ZYDIS_MNEMONIC_POR) {
        if (d.kind != Operand::Kind::Xmm) return false;
        const bool isXor = m == ZYDIS_MNEMONIC_XORPS || m == ZYDIS_MNEMONIC_XORPD || m == ZYDIS_MNEMONIC_PXOR;
        const bool isAnd = m == ZYDIS_MNEMONIC_ANDPS || m == ZYDIS_MNEMONIC_ANDPD || m == ZYDIS_MNEMONIC_PAND;
        if (isXor && s.kind == Operand::Kind::Xmm && s.reg == d.reg) {
            add(Op::Mov, d, Operand::makeImm(0, 16));
        } else {
            add(isXor ? Op::Xor : isAnd ? Op::And : Op::Or, d, d, val(s));
        }
        return true;
    }
    if (d.kind == Operand::Kind::Xmm) {
        add(s.kind == Operand::Kind::Mem ? Op::Load : Op::Mov, d, s);
    } else if (d.kind == Operand::Kind::Mem && s.kind == Operand::Kind::Xmm) {
        add(Op::Store, d, s);
    } else {
        return false;
    }
    return true;
}

// shlx / shrx / sarx dst, src, count: a shift that leaves the flags alone and does not overwrite its source.
bool Lowerer::lowerShiftNoFlags(Op op) {
    const unsigned sz = ops_[0].size / 8;
    Operand d, s, c;
    if (insn_.operand_count_visible != 3 || !conv(ops_[0], sz, d) || !conv(ops_[1], sz, s) ||
        !conv(ops_[2], sz, c) || d.kind != Operand::Kind::Reg || c.kind != Operand::Kind::Reg)
        return false;
    add(op, d, val(s), c);
    return true;
}

// psrldq / pslldq xmm, imm: shift the whole register by a number of bytes (16 or more clears it).
bool Lowerer::lowerByteShift(Op op) {
    Operand d;
    if (insn_.operand_count_visible != 2 || !conv(ops_[0], 16, d) || d.kind != Operand::Kind::Xmm ||
        ops_[1].type != ZYDIS_OPERAND_TYPE_IMMEDIATE)
        return false;
    const std::uint64_t bytes = ops_[1].imm.value.u & 0xFF;
    if (bytes > 15)
        add(Op::Mov, d, Operand::makeImm(0, 16));
    else if (bytes != 0)
        add(op, d, d, Operand::makeImm(static_cast<std::int64_t>(bytes * 8), 2));
    else
        add(Op::Nop);
    return true;
}

// bt: CF = a bit of the operand. The Bt op does not store anything.
bool Lowerer::lowerBt() {
    const unsigned sz = ops_[0].size / 8;
    Operand a, b;
    if (!conv(ops_[0], sz, a) || !conv(ops_[1], ops_[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE ? 1 : sz, b)) return false;
    if (a.kind == Operand::Kind::Mem && b.kind == Operand::Kind::Imm) a = val(a);  // a bit inside [m]
    if (b.kind == Operand::Kind::Imm) b = Operand::makeImm(b.imm & (sz * 8 - 1), 1);
    add(Op::Bt, {}, a, b, FlagEffect::Bit);
    return true;
}

// bsf / bsr / tzcnt / lzcnt / popcnt / bswap: dst = name(src).
bool Lowerer::lowerBitScan(const char* name) {
    const unsigned sz = ops_[0].size / 8;
    Operand d, s;
    if (!conv(ops_[0], sz, d) || d.kind != Operand::Kind::Reg) return false;
    if (insn_.operand_count_visible == 1) {
        s = d;  // bswap
    } else {
        if (!conv(ops_[1], sz, s)) return false;
        s = val(s);
    }
    if (!intrinsic(name, d, s)) return false;
    if (insn_.operand_count_visible == 1) out.back().flags = FlagEffect::None;  // bswap leaves the flags alone
    return true;
}

// mul / imul with one operand: rdx:rax = rax * x.
bool Lowerer::lowerWideMultiply(Op high) {
    const unsigned sz = ops_[0].size / 8;
    if (sz != 2 && sz != 4 && sz != 8) return false;  // 8-bit: ax = al * x, not lifted
    Operand x;
    if (!conv(ops_[0], sz, x)) return false;
    x = val(x);
    const Operand acc = Operand::makeReg(0, static_cast<std::uint8_t>(sz));
    const Operand hiReg = Operand::makeReg(2, static_cast<std::uint8_t>(sz));
    const Operand lo = temp(sz), hi = temp(sz);
    add(Op::Mul, lo, acc, x, FlagEffect::Clobber);
    add(high, hi, acc, x);
    add(Op::Mov, acc, lo);
    add(Op::Mov, hiReg, hi);
    return true;
}

// Scalar xmm operand of `size` bytes (a double or a float), or a memory operand of that size.
static void scalar(Operand& o, unsigned size) {
    if (o.kind == Operand::Kind::Xmm) o.size = static_cast<std::uint8_t>(size);
}

// addsd / subsd / mulsd / divsd and the single precision forms.
bool Lowerer::lowerScalarFloat(Op op, unsigned size) {
    Operand d, s;
    if (!conv(ops_[0], size, d) || !conv(ops_[1], size, s) || d.kind != Operand::Kind::Xmm) return false;
    scalar(d, size);
    scalar(s, size);
    s = val(s);
    add(op, d, d, s);
    return true;
}

// movsd / movss: between xmm registers and memory.
bool Lowerer::lowerScalarMove(unsigned size) {
    Operand d, s;
    if (!conv(ops_[0], size, d) || !conv(ops_[1], size, s)) return false;
    scalar(d, size);
    scalar(s, size);
    if (d.kind == Operand::Kind::Xmm) {
        if (s.kind != Operand::Kind::Xmm && s.kind != Operand::Kind::Mem) return false;
        add(s.kind == Operand::Kind::Mem ? Op::Load : Op::Mov, d, s);
    } else if (d.kind == Operand::Kind::Mem && s.kind == Operand::Kind::Xmm) {
        add(Op::Store, d, s);
    } else {
        return false;
    }
    return true;
}

// movq / movd between xmm registers, general registers and memory (the low 64 / 32 bits).
bool Lowerer::lowerXmmGpr(unsigned size) {
    Operand d, s;
    if (!conv(ops_[0], size, d) || !conv(ops_[1], size, s)) return false;
    scalar(d, size);
    scalar(s, size);
    const bool dx = d.kind == Operand::Kind::Xmm, sx = s.kind == Operand::Kind::Xmm;
    if (!dx && !sx) return false;
    if (dx && (s.kind == Operand::Kind::Reg || sx)) {
        add(Op::Mov, d, s);
    } else if (dx && s.kind == Operand::Kind::Mem) {
        add(Op::Load, d, s);
    } else if (sx && d.kind == Operand::Kind::Reg) {
        add(Op::Mov, d, s);
    } else if (sx && d.kind == Operand::Kind::Mem) {
        add(Op::Store, d, s);
    } else {
        return false;
    }
    return true;
}

// comisd / ucomisd / comiss / ucomiss
bool Lowerer::lowerFloatCompare(unsigned size) {
    Operand a, b;
    if (!conv(ops_[0], size, a) || !conv(ops_[1], size, b) || a.kind != Operand::Kind::Xmm) return false;
    scalar(a, size);
    scalar(b, size);
    add(Op::FCmp, {}, a, val(b), FlagEffect::FCompare);
    return true;
}

bool Lowerer::intrinsic(const char* name, Operand dst, Operand a, Operand b) {
    Inst& in = add(Op::Intrinsic, dst, a, b, FlagEffect::Clobber);
    in.text = name;
    return true;
}

// True if, in the block so far, rdx is known to be the sign extension of the accumulator (signed) or
// zero (unsigned): the last thing to touch rdx (and, when signed, rax) is a cdq / cqo / cwd or a zeroing.
// Anything else, a call or an instruction that is not lifted included, makes it unknown.
bool Lowerer::highHalfIsExtension(bool isSigned, unsigned size) const {
    if (!before_) return false;
    for (auto it = before_->rbegin(); it != before_->rend(); ++it) {
        const Inst& p = *it;
        if (p.op == Op::Call || p.op == Op::Asm) return false;
        const bool writesRdx = p.dst.kind == Operand::Kind::Reg && p.dst.reg == 2;
        const bool writesRax = p.dst.kind == Operand::Kind::Reg && p.dst.reg == 0;
        if (writesRdx) {
            if (isSigned) {  // edx = eax >>s 31 (rdx = rax >>s 63, dx = ax >>s 15)
                return p.op == Op::Sar && p.dst.size == size && p.a.kind == Operand::Kind::Reg && p.a.reg == 0 &&
                       p.a.size == size && p.b.kind == Operand::Kind::Imm &&
                       p.b.imm == static_cast<std::int64_t>(size * 8 - 1);
            }
            if (p.dst.size < size) return false;  // a partial write leaves the rest of rdx as it was
            const bool movZero = p.op == Op::Mov && p.a.kind == Operand::Kind::Imm && p.a.imm == 0;
            const bool xorSelf = p.op == Op::Xor && p.a.kind == Operand::Kind::Reg && p.b.kind == Operand::Kind::Reg &&
                                 p.a.reg == 2 && p.b.reg == 2;
            return movZero || xorSelf;
        }
        if (writesRax && isSigned) return false;  // rax changed after the sign was taken
    }
    return false;
}

// idiv / div r/m: rax = rax / x, rdx = rax % x (see the note in ir.h on the dividend).
bool Lowerer::lowerDivide(Op quotient, Op remainder) {
    const unsigned sz = ops_[0].size / 8;
    if (sz != 2 && sz != 4 && sz != 8) return false;  // 8-bit: ax / x, not lifted
    Operand x;
    if (!conv(ops_[0], sz, x)) return false;
    x = val(x);
    const Operand acc = Operand::makeReg(0, static_cast<std::uint8_t>(sz));
    const Operand rem = Operand::makeReg(2, static_cast<std::uint8_t>(sz));
    Operand dividend = acc;
    if (!highHalfIsExtension(quotient == Op::SDiv, sz)) {  // a real rdx:rax dividend
        dividend = temp(sz * 2);
        add(Op::Concat, dividend, rem, acc);
    }
    const Operand q = temp(sz), r = temp(sz);
    add(quotient, q, dividend, x, FlagEffect::Clobber);  // the flags are undefined after a division
    add(remainder, r, dividend, x);
    add(Op::Mov, acc, q);
    add(Op::Mov, rem, r);
    return true;
}

// cwd / cdq / cqo: rdx = the sign of the accumulator, all ones or zero.
bool Lowerer::signToRdx(unsigned size) {
    add(Op::Sar, Operand::makeReg(2, static_cast<std::uint8_t>(size)),
        Operand::makeReg(0, static_cast<std::uint8_t>(size)), Operand::makeImm(size * 8 - 1, 1));
    return true;
}

// cbw / cwde / cdqe: the accumulator's lower half, sign extended to `size` bytes.
bool Lowerer::extendAccumulator(unsigned size) {
    add(Op::SExt, Operand::makeReg(0, static_cast<std::uint8_t>(size)),
        Operand::makeReg(0, static_cast<std::uint8_t>(size / 2)));
    return true;
}

// call / jmp (jcc is handled by the caller)
bool Lowerer::lowerBranch(bool isCall) {
    std::uint64_t target = 0;
    if (directTarget(ops_[0], target)) {
        if (isCall) {
            add(Op::Call, {}, Operand::makeImm(static_cast<std::int64_t>(target), 8), {}, FlagEffect::Clobber);
        } else {
            Inst& j = add(Op::Jmp);
            j.target = target;
            j.external = isExternal_(target);
        }
        return true;
    }
    Operand a;
    if (!conv(ops_[0], 8, a) || (a.kind != Operand::Kind::Reg && a.kind != Operand::Kind::Mem)) return false;
    add(isCall ? Op::Call : Op::JmpInd, {}, a, {}, isCall ? FlagEffect::Clobber : FlagEffect::None);
    return true;
}

bool Lowerer::lower() {
    const ZydisMnemonic m = insn_.mnemonic;

    if (const Cond c = condOf(m); c != Cond::None) {
        if (insn_.meta.category == ZYDIS_CATEGORY_COND_BR) {
            std::uint64_t target = 0;
            if (!directTarget(ops_[0], target)) return false;
            Inst& br = add(Op::Br);
            br.cond = c;
            br.target = target;
            br.external = isExternal_(target);
            return true;
        }
        Operand d;
        if (!conv(ops_[0], ops_[0].size / 8, d)) return false;
        if (insn_.meta.category == ZYDIS_CATEGORY_CMOV) {
            Operand s;
            if (!conv(ops_[1], d.size, s) || d.kind != Operand::Kind::Reg) return false;
            s = val(s);
            add(Op::CMov, d, s).cond = c;
            return true;
        }
        // setcc
        if (d.kind == Operand::Kind::Reg) {
            add(Op::SetCC, d).cond = c;
        } else if (d.kind == Operand::Kind::Mem) {
            const Operand t = temp(1);
            add(Op::SetCC, t).cond = c;
            add(Op::Store, d, t);
        } else {
            return false;
        }
        return true;
    }

    switch (m) {
        case ZYDIS_MNEMONIC_MOV: {
            const unsigned sz = ops_[0].size / 8;
            Operand d, s;
            if (!conv(ops_[0], sz, d) || !conv(ops_[1], sz, s)) return false;
            if (d.kind == Operand::Kind::Reg) {
                add(s.kind == Operand::Kind::Mem ? Op::Load : Op::Mov, d, s);
            } else if (d.kind == Operand::Kind::Mem && s.kind != Operand::Kind::Mem) {
                add(Op::Store, d, s);
            } else {
                return false;
            }
            return true;
        }
        case ZYDIS_MNEMONIC_MOVZX: return lowerExtend(Op::ZExt);
        case ZYDIS_MNEMONIC_MOVSX:
        case ZYDIS_MNEMONIC_MOVSXD: return lowerExtend(Op::SExt);
        case ZYDIS_MNEMONIC_LEA: {
            Operand d, s;
            if (!conv(ops_[0], ops_[0].size / 8, d) || !conv(ops_[1], 8, s) || d.kind != Operand::Kind::Reg ||
                s.kind != Operand::Kind::Mem)
                return false;
            add(Op::Lea, d, s);
            return true;
        }
        case ZYDIS_MNEMONIC_ADD: return lowerAlu(Op::Add, FlagEffect::Result);
        case ZYDIS_MNEMONIC_SUB: return lowerAlu(Op::Sub, FlagEffect::Result);
        case ZYDIS_MNEMONIC_AND: return lowerAlu(Op::And, FlagEffect::Logic);
        case ZYDIS_MNEMONIC_OR: return lowerAlu(Op::Or, FlagEffect::Logic);
        case ZYDIS_MNEMONIC_XOR: return lowerAlu(Op::Xor, FlagEffect::Logic);
        case ZYDIS_MNEMONIC_INC: return lowerUnary(Op::Add, FlagEffect::ZeroSign);
        case ZYDIS_MNEMONIC_DEC: return lowerUnary(Op::Sub, FlagEffect::ZeroSign);
        case ZYDIS_MNEMONIC_NEG: return lowerUnary(Op::Neg, FlagEffect::Result);
        case ZYDIS_MNEMONIC_NOT: return lowerUnary(Op::Not, FlagEffect::None);
        case ZYDIS_MNEMONIC_SHL: return lowerShift(Op::Shl);
        case ZYDIS_MNEMONIC_SHR: return lowerShift(Op::Shr);
        case ZYDIS_MNEMONIC_SAR: return lowerShift(Op::Sar);
        case ZYDIS_MNEMONIC_ROL: return lowerShift(Op::Rol);
        case ZYDIS_MNEMONIC_ROR: return lowerShift(Op::Ror);
        case ZYDIS_MNEMONIC_ADC: return lowerAlu(Op::Adc, FlagEffect::Clobber);
        case ZYDIS_MNEMONIC_SBB: return lowerAlu(Op::Sbb, FlagEffect::Clobber);
        case ZYDIS_MNEMONIC_BTR: return lowerBitTest(Op::And);
        case ZYDIS_MNEMONIC_BTS: return lowerBitTest(Op::Or);
        case ZYDIS_MNEMONIC_BTC: return lowerBitTest(Op::Xor);
        case ZYDIS_MNEMONIC_XCHG: return lowerExchange();
        case ZYDIS_MNEMONIC_MOVUPS:
        case ZYDIS_MNEMONIC_MOVAPS:
        case ZYDIS_MNEMONIC_MOVDQU:
        case ZYDIS_MNEMONIC_MOVDQA:
        case ZYDIS_MNEMONIC_XORPS:
        case ZYDIS_MNEMONIC_XORPD:
        case ZYDIS_MNEMONIC_PXOR:
        case ZYDIS_MNEMONIC_ANDPS:
        case ZYDIS_MNEMONIC_ANDPD:
        case ZYDIS_MNEMONIC_PAND:
        case ZYDIS_MNEMONIC_ORPS:
        case ZYDIS_MNEMONIC_ORPD:
        case ZYDIS_MNEMONIC_POR: return lowerVectorMove();
        case ZYDIS_MNEMONIC_ADDSD: return lowerScalarFloat(Op::FAdd, 8);
        case ZYDIS_MNEMONIC_SUBSD: return lowerScalarFloat(Op::FSub, 8);
        case ZYDIS_MNEMONIC_MULSD: return lowerScalarFloat(Op::FMul, 8);
        case ZYDIS_MNEMONIC_DIVSD: return lowerScalarFloat(Op::FDiv, 8);
        case ZYDIS_MNEMONIC_ADDSS: return lowerScalarFloat(Op::FAdd, 4);
        case ZYDIS_MNEMONIC_SUBSS: return lowerScalarFloat(Op::FSub, 4);
        case ZYDIS_MNEMONIC_MULSS: return lowerScalarFloat(Op::FMul, 4);
        case ZYDIS_MNEMONIC_DIVSS: return lowerScalarFloat(Op::FDiv, 4);
        case ZYDIS_MNEMONIC_COMISD:
        case ZYDIS_MNEMONIC_UCOMISD: return lowerFloatCompare(8);
        case ZYDIS_MNEMONIC_COMISS:
        case ZYDIS_MNEMONIC_UCOMISS: return lowerFloatCompare(4);
        case ZYDIS_MNEMONIC_MOVSS: return lowerScalarMove(4);
        case ZYDIS_MNEMONIC_MOVQ: return lowerXmmGpr(8);
        case ZYDIS_MNEMONIC_MOVD: return lowerXmmGpr(4);
        case ZYDIS_MNEMONIC_SHLX: return lowerShiftNoFlags(Op::Shl);
        case ZYDIS_MNEMONIC_SHRX: return lowerShiftNoFlags(Op::Shr);
        case ZYDIS_MNEMONIC_SARX: return lowerShiftNoFlags(Op::Sar);
        case ZYDIS_MNEMONIC_PSRLDQ: return lowerByteShift(Op::Shr);
        case ZYDIS_MNEMONIC_PSLLDQ: return lowerByteShift(Op::Shl);
        case ZYDIS_MNEMONIC_BT: return lowerBt();
        case ZYDIS_MNEMONIC_BSF: return lowerBitScan("bsf");
        case ZYDIS_MNEMONIC_BSR: return lowerBitScan("bsr");
        case ZYDIS_MNEMONIC_TZCNT: return lowerBitScan("tzcnt");
        case ZYDIS_MNEMONIC_LZCNT: return lowerBitScan("lzcnt");
        case ZYDIS_MNEMONIC_POPCNT: return lowerBitScan("popcnt");
        case ZYDIS_MNEMONIC_BSWAP: return lowerBitScan("bswap");
        case ZYDIS_MNEMONIC_SYSCALL: return intrinsic("syscall");
        case ZYDIS_MNEMONIC_XADD: {
            const unsigned sz = ops_[0].size / 8;
            Operand d, s;
            if (!conv(ops_[0], sz, d) || !conv(ops_[1], sz, s) || d.kind != Operand::Kind::Mem ||
                s.kind != Operand::Kind::Reg)
                return false;
            return intrinsic((insn_.attributes & ZYDIS_ATTRIB_HAS_LOCK) ? "lock xadd" : "xadd", s, d);
        }
        case ZYDIS_MNEMONIC_PREFETCHW:
        case ZYDIS_MNEMONIC_PREFETCHT0:
        case ZYDIS_MNEMONIC_PREFETCHT1:
        case ZYDIS_MNEMONIC_PREFETCHT2:
        case ZYDIS_MNEMONIC_PREFETCHNTA:
        case ZYDIS_MNEMONIC_LFENCE:
        case ZYDIS_MNEMONIC_SFENCE:
        case ZYDIS_MNEMONIC_MFENCE:
        case ZYDIS_MNEMONIC_PAUSE:
            add(Op::Nop);
            return true;
        case ZYDIS_MNEMONIC_CPUID: return intrinsic("cpuid");
        case ZYDIS_MNEMONIC_XGETBV: return intrinsic("xgetbv");
        case ZYDIS_MNEMONIC_RDTSC: return intrinsic("rdtsc");
        case ZYDIS_MNEMONIC_CMPXCHG: {
            const unsigned sz = ops_[0].size / 8;
            Operand d, s;
            if (!conv(ops_[0], sz, d) || !conv(ops_[1], sz, s) || d.kind != Operand::Kind::Mem ||
                s.kind != Operand::Kind::Reg)
                return false;
            return intrinsic((insn_.attributes & ZYDIS_ATTRIB_HAS_LOCK) ? "lock cmpxchg" : "cmpxchg",
                             Operand::makeReg(0, static_cast<std::uint8_t>(sz)), d, s);
        }
        case ZYDIS_MNEMONIC_STOSB: case ZYDIS_MNEMONIC_STOSW: case ZYDIS_MNEMONIC_STOSD: case ZYDIS_MNEMONIC_STOSQ:
        case ZYDIS_MNEMONIC_MOVSB: case ZYDIS_MNEMONIC_MOVSW: case ZYDIS_MNEMONIC_MOVSD: case ZYDIS_MNEMONIC_MOVSQ: {
            if (m == ZYDIS_MNEMONIC_MOVSD && insn_.meta.category != ZYDIS_CATEGORY_STRINGOP) return lowerScalarMove(8);
            // (movsd is also an SSE instruction: the string form is the one with the rep prefix.)
            if (!(insn_.attributes & ZYDIS_ATTRIB_HAS_REP) || insn_.meta.category != ZYDIS_CATEGORY_STRINGOP) return false;
            const bool stos = m >= ZYDIS_MNEMONIC_STOSB && m <= ZYDIS_MNEMONIC_STOSQ;
            const unsigned sz = ops_[0].size / 8;
            static const char* const names[2][4] = {{"rep stosb", "rep stosw", "rep stosd", "rep stosq"},
                                                    {"rep movsb", "rep movsw", "rep movsd", "rep movsq"}};
            return intrinsic(names[stos ? 0 : 1][sz == 1 ? 0 : sz == 2 ? 1 : sz == 4 ? 2 : 3]);
        }
        case ZYDIS_MNEMONIC_INT:
            if (ops_[0].imm.value.u == 0x29) {  // __fastfail: does not return
                add(Op::Trap);
                return true;
            }
            return intrinsic("int", {}, Operand::makeImm(static_cast<std::int64_t>(ops_[0].imm.value.u), 1));
        case ZYDIS_MNEMONIC_IMUL: {
            const unsigned sz = ops_[0].size / 8;
            Operand d, a, b;
            if (insn_.operand_count_visible == 2) {
                if (!conv(ops_[0], sz, d) || !conv(ops_[1], sz, b) || d.kind != Operand::Kind::Reg) return false;
                add(Op::Mul, d, d, val(b), FlagEffect::Clobber);
                return true;
            }
            if (insn_.operand_count_visible == 3) {
                if (!conv(ops_[0], sz, d) || !conv(ops_[1], sz, a) || !conv(ops_[2], sz, b) ||
                    d.kind != Operand::Kind::Reg)
                    return false;
                add(Op::Mul, d, val(a), b, FlagEffect::Clobber);
                return true;
            }
            if (insn_.operand_count_visible == 1) return lowerWideMultiply(Op::MulHiS);
            return false;
        }
        case ZYDIS_MNEMONIC_MUL: return lowerWideMultiply(Op::MulHiU);
        case ZYDIS_MNEMONIC_IDIV: return lowerDivide(Op::SDiv, Op::SRem);
        case ZYDIS_MNEMONIC_DIV: return lowerDivide(Op::UDiv, Op::URem);
        // Sign of the accumulator into rdx: edx = eax >>s 31.
        case ZYDIS_MNEMONIC_CWD: return signToRdx(2);
        case ZYDIS_MNEMONIC_CDQ: return signToRdx(4);
        case ZYDIS_MNEMONIC_CQO: return signToRdx(8);
        // Sign extension within the accumulator: ax = sext(al), eax = sext(ax), rax = sext(eax).
        case ZYDIS_MNEMONIC_CBW: return extendAccumulator(2);
        case ZYDIS_MNEMONIC_CWDE: return extendAccumulator(4);
        case ZYDIS_MNEMONIC_CDQE: return extendAccumulator(8);
        case ZYDIS_MNEMONIC_CMP:
        case ZYDIS_MNEMONIC_TEST: {
            const unsigned sz = ops_[0].size / 8;
            Operand a, b;
            if (!conv(ops_[0], sz, a) || !conv(ops_[1], sz, b)) return false;
            a = val(a);
            b = val(b);
            const bool cmp = m == ZYDIS_MNEMONIC_CMP;
            add(cmp ? Op::Cmp : Op::Test, {}, a, b, cmp ? FlagEffect::Compare : FlagEffect::Test);
            return true;
        }
        case ZYDIS_MNEMONIC_PUSH: {
            if (ops_[0].size != 64) return false;
            Operand s;
            if (!conv(ops_[0], 8, s)) return false;
            if (s.kind == Operand::Kind::Reg && s.reg == kRsp) return false;
            s = val(s);
            add(Op::Sub, rsp(), rsp(), Operand::makeImm(8, 8));
            add(Op::Store, stackTop(), s);
            return true;
        }
        case ZYDIS_MNEMONIC_POP: {
            Operand d;
            if (ops_[0].size != 64 || !conv(ops_[0], 8, d) || d.kind != Operand::Kind::Reg || d.reg == kRsp)
                return false;
            add(Op::Load, d, stackTop());
            add(Op::Add, rsp(), rsp(), Operand::makeImm(8, 8));
            return true;
        }
        case ZYDIS_MNEMONIC_LEAVE: {
            const Operand rbp = Operand::makeReg(kRbp, 8);
            add(Op::Mov, rsp(), rbp);
            add(Op::Load, rbp, stackTop());
            add(Op::Add, rsp(), rsp(), Operand::makeImm(8, 8));
            return true;
        }
        case ZYDIS_MNEMONIC_CALL: return lowerBranch(true);
        case ZYDIS_MNEMONIC_JMP: return lowerBranch(false);
        case ZYDIS_MNEMONIC_RET:
            add(Op::Ret);
            return true;
        case ZYDIS_MNEMONIC_INT3:
        case ZYDIS_MNEMONIC_UD2:
        case ZYDIS_MNEMONIC_HLT:
            add(Op::Trap);
            return true;
        case ZYDIS_MNEMONIC_NOP:
        case ZYDIS_MNEMONIC_ENDBR64:
        case ZYDIS_MNEMONIC_ENDBR32:
            add(Op::Nop);
            return true;
        default:
            return false;
    }
}

bool endsFlow(const ZydisDecodedInstruction& insn, const ZydisDecodedOperand* ops) {
    return insn.meta.category == ZYDIS_CATEGORY_RET || insn.meta.category == ZYDIS_CATEGORY_UNCOND_BR ||
           insn.mnemonic == ZYDIS_MNEMONIC_INT3 || insn.mnemonic == ZYDIS_MNEMONIC_HLT ||
           insn.mnemonic == ZYDIS_MNEMONIC_UD2 ||
           (insn.mnemonic == ZYDIS_MNEMONIC_INT && ops[0].imm.value.u == 0x29);
}

bool endsBlock(Op op) { return op == Op::Jmp || op == Op::JmpInd || op == Op::Ret || op == Op::Trap; }

}  // namespace

std::optional<ir::Function> Lifter::lift(std::uint32_t entry) const {
    if (disassembly_.codeAt(entry).empty()) return std::nullopt;

    ZydisDecoder decoder;
    ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
    ZydisFormatter formatter;
    ZydisFormatterInit(&formatter, ZYDIS_FORMATTER_STYLE_INTEL);

    struct Decoded {
        ZydisDecodedInstruction insn;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
    };
    std::map<std::uint32_t, Decoded> insns;  // by RVA
    std::set<std::uint32_t> leaders{entry};

    // A jump to another function's start is a tail call, not part of this function.
    // A function does not run past the start of the next one, so a jump there or beyond is external too.
    const auto nextFn = analysis_.functions().upper_bound(entry);
    const std::uint32_t limit = nextFn == analysis_.functions().end() ? 0xFFFFFFFFu : nextFn->first;
    auto isTailCall = [&](std::uint32_t rva) {
        return rva != entry && (analysis_.functionAt(rva) != nullptr || rva >= limit);
    };
    auto toRva = [&](std::uint64_t va, std::uint32_t& rva) {
        if (va < imageBase_ || va - imageBase_ > 0xFFFFFFFFull) return false;
        rva = static_cast<std::uint32_t>(va - imageBase_);
        return true;
    };

    // Phase 1: find the instructions of the function and where blocks begin.
    std::vector<std::uint32_t> work{entry};
    while (!work.empty()) {
        std::uint32_t rva = work.back();
        work.pop_back();
        while (!insns.count(rva) && rva < limit) {
            const auto code = disassembly_.codeAt(rva);
            if (code.empty()) break;
            Decoded d;
            if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, code.data(), code.size(), &d.insn, d.ops))) break;
            const Decoded& dd = insns.emplace(rva, d).first->second;

            const auto cat = dd.insn.meta.category;
            if (cat == ZYDIS_CATEGORY_COND_BR || cat == ZYDIS_CATEGORY_UNCOND_BR) {
                const ZydisDecodedOperand& op = dd.ops[0];
                std::uint32_t t;
                if (dd.insn.operand_count_visible > 0 && op.type == ZYDIS_OPERAND_TYPE_IMMEDIATE &&
                    op.imm.is_relative) {
                    ZyanU64 target = 0;
                    if (ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&dd.insn, &op, imageBase_ + rva, &target)) &&
                        toRva(target, t) && !isTailCall(t) && !disassembly_.codeAt(t).empty()) {
                        leaders.insert(t);
                        work.push_back(t);
                    }
                }
                if (cat == ZYDIS_CATEGORY_COND_BR) leaders.insert(rva + dd.insn.length);
            }
            if (endsFlow(dd.insn, dd.ops)) break;
            rva += dd.insn.length;
        }
    }

    ir::Function fn;
    fn.entry = imageBase_ + entry;
    if (nextFn != analysis_.functions().end()) fn.nextEntry = imageBase_ + nextFn->first;
    if (const Function* known = analysis_.functionAt(entry); known && !known->name.empty()) {
        fn.name = known->name;
    } else {
        char sub[24];
        std::snprintf(sub, sizeof sub, "sub_%08X", entry);
        fn.name = sub;
    }

    auto isExternal = [&](std::uint64_t va) {
        std::uint32_t t;
        return !toRva(va, t) || isTailCall(t) || !insns.count(t);
    };

    // Phase 2: one block per leader, lowered instruction by instruction.
    for (const std::uint32_t leader : leaders) {
        if (!insns.count(leader)) continue;
        Block block;
        block.start = imageBase_ + leader;
        std::uint32_t rva = leader;
        while (true) {
            const Decoded& d = insns.at(rva);
            const std::uint64_t va = imageBase_ + rva;
            Lowerer lowerer(d.insn, d.ops, va, fn, isExternal, &block.insts);
            if (lowerer.lower() && !lowerer.out.empty()) {
                for (Inst& in : lowerer.out) block.insts.push_back(std::move(in));
            } else {
                Inst in;
                in.op = Op::Asm;
                in.flags = FlagEffect::Clobber;
                in.addr = va;
                char text[256] = "?";
                ZydisFormatterFormatInstruction(&formatter, &d.insn, d.ops, d.insn.operand_count_visible, text,
                                                sizeof text, va, ZYAN_NULL);
                in.text = text;
                if (in.text == "vzeroupper") in.flags = FlagEffect::None;  // touches neither flags nor GPRs
                const auto code = disassembly_.codeAt(rva);
                char hex[4];
                for (std::size_t i = 0; i < d.insn.length && i < code.size(); ++i) {
                    std::snprintf(hex, sizeof hex, "%02X", static_cast<unsigned>(code[i]));
                    if (i) in.raw += ' ';
                    in.raw += hex;
                }
                block.insts.push_back(std::move(in));
            }

            const std::uint32_t next = rva + d.insn.length;
            const Op last = block.insts.back().op;
            if (last == Op::Br) {
                block.fallthrough = imageBase_ + next;
                break;
            }
            if (endsBlock(last)) break;
            if (leaders.count(next)) {
                block.fallthrough = imageBase_ + next;
                break;
            }
            if (!insns.count(next)) break;
            rva = next;
        }
        fn.blocks.push_back(std::move(block));
    }
    fn.signature = ir::recoverSignature(fn);
    return fn;
}
