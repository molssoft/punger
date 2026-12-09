#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <vector>

#include "ir.h"

namespace ir {
namespace {

constexpr std::uint8_t kRsp = 4, kRbp = 5;

// Position of a register among the Windows x64 integer argument registers (rcx, rdx, r8, r9), or -1.
int argPosition(std::uint8_t reg) {
    switch (reg) {
        case 1: return 0;
        case 2: return 1;
        case 8: return 2;
        case 9: return 3;
        default: return -1;
    }
}

// What is known on entry to a block, along the paths walked so far.
struct State {
    std::uint8_t unwritten = 0x0F;           // bit per argument register: may still hold its entry value
    std::optional<std::int64_t> sp, bp;      // rsp / rbp minus rsp at function entry, when known
    bool valid = false;                      // some path has reached the block

    // Folds `o` into this state; true if this changed.
    bool merge(const State& o) {
        if (!o.valid) return false;
        if (!valid) {
            *this = o;
            return true;
        }
        const State before = *this;
        unwritten |= o.unwritten;
        if (sp != o.sp) sp.reset();
        if (bp != o.bp) bp.reset();
        return unwritten != before.unwritten || sp != before.sp || bp != before.bp;
    }
};

class Walker {
public:
    std::uint8_t inputs = 0;
    std::set<std::int64_t> stackReads;

    // Applies one instruction to `s`, recording what it reads.
    void step(const Inst& in, State& s) {
        switch (in.op) {
            case Op::Mov:
            case Op::ZExt: case Op::SExt: case Op::Trunc:
            case Op::Neg: case Op::Not:
                read(in.a, s);
                write(in, s);
                break;
            case Op::Load:
                read(in.a, s);
                noteStack(in.a, s);
                write(in, s);
                break;
            case Op::Store:
                read(in.dst, s);  // the address registers
                read(in.a, s);
                break;
            case Op::Lea:
                read(in.a, s);
                noteStack(in.a, s);
                write(in, s);
                break;
            case Op::Add: case Op::Sub: case Op::Mul: case Op::And: case Op::Or: case Op::Xor:
            case Op::Shl: case Op::Shr: case Op::Sar: case Op::Rol: case Op::Ror: case Op::Adc: case Op::Sbb:
            case Op::MulHiU: case Op::MulHiS:
            case Op::FAdd: case Op::FSub: case Op::FMul: case Op::FDiv: case Op::Concat:
            case Op::SDiv: case Op::UDiv: case Op::SRem: case Op::URem:
                // xor r, r and sub r, r zero the register without reading it.
                if (!((in.op == Op::Xor || in.op == Op::Sub) && in.a.kind == Operand::Kind::Reg &&
                      in.b.kind == Operand::Kind::Reg && in.a.reg == in.b.reg)) {
                    read(in.a, s);
                    read(in.b, s);
                }
                write(in, s);
                break;
            case Op::Cmp: case Op::Test: case Op::Bt: case Op::FCmp:
                read(in.a, s);
                read(in.b, s);
                break;
            case Op::SetCC:
                write(in, s);
                break;
            case Op::CMov:  // writes only when the condition holds, so the old value is read too
                read(in.a, s);
                read(in.dst, s);
                break;
            case Op::JmpInd:
                read(in.a, s);
                break;
            case Op::Call:
                read(in.a, s);
                s.unwritten = 0;  // the argument registers are clobbered by the callee
                break;
            case Op::Intrinsic:
                if (in.dst.isNone()) {
                    read(in.a, s);
                    noteStack(in.a, s);
                    read(in.b, s);
                    // cpuid, syscall, rep stos: implicit registers, assume the argument ones change
                    if (in.a.kind != Operand::Kind::Mem && in.a.kind != Operand::Kind::Reg) s.unwritten = 0;
                } else {
                    if (in.a.kind == Operand::Kind::Mem) read(in.dst, s);  // cmpxchg / xadd: dst is an input too
                    read(in.a, s);
                    noteStack(in.a, s);
                    read(in.b, s);
                    write(in, s);
                }
                break;
            case Op::Asm:
                // Not modelled: it may well write rdx (cqo, idiv), ecx (cpuid) and so on. Assuming it
                // writes all four avoids inventing arguments; the cost is missing ones read only after it.
                s.unwritten = 0;
                break;
            default:
                break;
        }
    }

private:
    // Notes the registers an operand reads: the register itself, or a memory operand's base and index.
    void read(const Operand& o, const State& s) {
        auto reg = [&](int r) {
            const int p = r < 0 ? -1 : argPosition(static_cast<std::uint8_t>(r));
            if (p >= 0 && (s.unwritten >> p & 1)) inputs |= static_cast<std::uint8_t>(1u << p);
        };
        if (o.kind == Operand::Kind::Reg) reg(o.reg);
        if (o.kind == Operand::Kind::Mem) {
            reg(o.mem.base);
            reg(o.mem.index);
        }
    }

    // A read of [rsp+d] or [rbp+d] that lies above the shadow space is a stack argument.
    void noteStack(const Operand& o, const State& s) {
        if (o.kind != Operand::Kind::Mem || o.mem.index >= 0 || o.mem.seg != Seg::None) return;
        std::optional<std::int64_t> base;
        if (o.mem.base == kRsp) base = s.sp;
        else if (o.mem.base == kRbp) base = s.bp;
        if (!base) return;
        const std::int64_t off = *base + o.mem.disp;
        if (off >= 0x28) stackReads.insert(off);
    }

    // Applies the write of `in.dst` and tracks rsp / rbp.
    void write(const Inst& in, State& s) {
        if (in.dst.kind != Operand::Kind::Reg) return;
        const std::uint8_t r = in.dst.reg;
        if (const int p = argPosition(r); p >= 0) s.unwritten &= static_cast<std::uint8_t>(~(1u << p));

        auto imm = [&](const Operand& o) { return o.kind == Operand::Kind::Imm; };
        if (r == kRsp) {
            if (in.op == Op::Sub && in.a.kind == Operand::Kind::Reg && in.a.reg == kRsp && imm(in.b) && s.sp)
                *s.sp -= in.b.imm;
            else if (in.op == Op::Add && in.a.kind == Operand::Kind::Reg && in.a.reg == kRsp && imm(in.b) && s.sp)
                *s.sp += in.b.imm;
            else if (in.op == Op::Mov && in.a.kind == Operand::Kind::Reg && in.a.reg == kRbp)
                s.sp = s.bp;
            else
                s.sp.reset();
        } else if (r == kRbp) {
            if (in.op == Op::Mov && in.a.kind == Operand::Kind::Reg && in.a.reg == kRsp)
                s.bp = s.sp;
            else
                s.bp.reset();
        }
    }
};

}  // namespace

Signature recoverSignature(const Function& f) {
    Signature sig;
    if (f.blocks.empty()) return sig;

    std::map<std::uint64_t, std::size_t> index;
    for (std::size_t i = 0; i < f.blocks.size(); ++i) index[f.blocks[i].start] = i;

    std::vector<State> in(f.blocks.size());
    in[0].valid = true;
    in[0].sp = 0;
    std::vector<std::size_t> work{0};
    Walker w;

    while (!work.empty()) {
        const std::size_t bi = work.back();
        work.pop_back();
        const Block& b = f.blocks[bi];
        State s = in[bi];
        for (const Inst& inst : b.insts) w.step(inst, s);

        auto flowTo = [&](std::uint64_t addr) {
            const auto it = index.find(addr);
            if (it != index.end() && in[it->second].merge(s)) work.push_back(it->second);
        };
        const Inst* last = b.insts.empty() ? nullptr : &b.insts.back();
        if (last && (last->op == Op::Br || last->op == Op::Jmp) && !last->external) flowTo(last->target);
        if (b.fallthrough) flowTo(*b.fallthrough);
    }

    sig.regArgs = w.inputs;
    sig.stackArgs.assign(w.stackReads.begin(), w.stackReads.end());
    return sig;
}

}  // namespace ir
