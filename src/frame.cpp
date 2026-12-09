#include "frame.h"

#include <algorithm>
#include <array>

namespace ir {

namespace {

constexpr std::uint8_t kRbp = 5, kRsp = 4;
constexpr std::uint8_t kArgRegs[4] = {1, 2, 8, 9};  // rcx, rdx, r8, r9: home slots at entry_rsp + 8, 0x10, 0x18, 0x20

bool isCalleeSaved(std::uint8_t r) { return r == 3 || r == 5 || r == 6 || r == 7 || (r >= 12 && r <= 15); }

bool isReg64(const Operand& o, std::uint8_t reg) {
    return o.kind == Operand::Kind::Reg && o.reg == reg && o.size == 8 && !o.high8;
}
bool isImm(const Operand& o) { return o.kind == Operand::Kind::Imm; }

// [base + disp] with no index and no segment.
bool plainMem(const Operand& o, std::uint8_t base) {
    return o.kind == Operand::Kind::Mem && o.mem.base == static_cast<std::int8_t>(base) && o.mem.index < 0 &&
           o.mem.seg == Seg::None;
}

bool memUsesRsp(const Operand& o) {
    return o.kind == Operand::Kind::Mem && (o.mem.base == kRsp || o.mem.index == kRsp);
}

bool touchesRsp(const Inst& in) {
    return (in.dst.kind == Operand::Kind::Reg && in.dst.reg == kRsp) || memUsesRsp(in.dst) || memUsesRsp(in.a) ||
           memUsesRsp(in.b);
}

// Instructions the scans do not look past: control flow, and anything whose effect on the stack is unknown.
bool endsScan(const Inst& in) {
    switch (in.op) {
        case Op::Call: case Op::Asm: case Op::Br: case Op::Jmp: case Op::JmpInd: case Op::Ret: case Op::Trap:
            return true;
        case Op::Intrinsic: return in.dst.isNone();
        default: return false;
    }
}

bool isPush(const Block& b, std::size_t i) {
    const Inst& in = b.insts[i];
    if (in.op != Op::Sub || !isReg64(in.dst, kRsp) || !isReg64(in.a, kRsp) || !isImm(in.b) || in.b.imm != 8) return false;
    if (i + 1 >= b.insts.size()) return false;
    const Inst& st = b.insts[i + 1];
    return st.op == Op::Store && plainMem(st.dst, kRsp) && st.dst.mem.disp == 0 && st.a.kind == Operand::Kind::Reg &&
           st.a.size == 8;
}

// rsp += n (n > 0 for a release), written as an add or as a subtract of a negative number.
bool rspAdjust(const Inst& in, std::int64_t& amount) {
    if (!isReg64(in.dst, kRsp) || !isReg64(in.a, kRsp) || !isImm(in.b)) return false;
    if (in.op == Op::Add) amount = in.b.imm;
    else if (in.op == Op::Sub) amount = -in.b.imm;
    else return false;
    return true;
}

bool contains(const std::vector<std::uint8_t>& v, std::uint8_t r) { return std::find(v.begin(), v.end(), r) != v.end(); }

void scanPrologue(const Function& f, Frame& fr) {
    const Block& b = f.blocks.front();
    auto& kind = fr.kind.front();

    std::int64_t delta = 0;                    // rsp = entry_rsp - delta
    std::array<bool, 16> aliasValid{};         // register holds entry_rsp + aliasOff
    std::array<std::int64_t, 16> aliasOff{};
    std::uint32_t written = 0;                 // registers overwritten by instructions skipped so far

    auto notWritten = [&](std::uint8_t r) { return !(written >> r & 1); };
    auto saveReg = [&](std::uint8_t r) {
        if (!contains(fr.savedRegs, r)) fr.savedRegs.push_back(r);
    };

    for (std::size_t i = 0; i < b.insts.size(); ++i) {
        const Inst& in = b.insts[i];
        if (endsScan(in)) break;

        if (isPush(b, i)) {
            const std::uint8_t r = b.insts[i + 1].a.reg;
            if (isCalleeSaved(r) && notWritten(r)) {
                kind[i] = kind[i + 1] = FrameKind::SaveReg;
                saveReg(r);
            }
            delta += 8;
            ++i;  // the store belongs to the push
            continue;
        }

        std::int64_t amount = 0;
        if (rspAdjust(in, amount)) {
            if (amount >= 0) break;  // a release: the prologue is over
            kind[i] = FrameKind::FrameAlloc;
            delta += -amount;
            fr.reserved += static_cast<std::uint64_t>(-amount);
            continue;
        }

        // rbp = rsp / lea rbp, [rsp + d] after rbp was saved: a frame pointer.
        if (in.dst.kind == Operand::Kind::Reg && in.dst.size == 8 && !in.dst.high8 && in.dst.reg != kRsp) {
            std::int64_t off = 0;
            bool fromRsp = false;
            if (in.op == Op::Mov && isReg64(in.a, kRsp)) fromRsp = true;
            else if (in.op == Op::Lea && plainMem(in.a, kRsp)) { fromRsp = true; off = in.a.mem.disp; }
            if (fromRsp) {
                aliasValid[in.dst.reg] = true;
                aliasOff[in.dst.reg] = -delta + off;
                if (in.dst.reg == kRbp && contains(fr.savedRegs, kRbp)) {
                    kind[i] = FrameKind::FramePtr;
                    fr.framePointer = true;
                }
                continue;  // other copies of rsp stay visible: the code may use them later
            }
        }

        if (in.op == Op::Store && in.dst.kind == Operand::Kind::Mem && in.a.kind == Operand::Kind::Reg && in.a.size == 8 &&
            in.dst.mem.index < 0 && in.dst.mem.seg == Seg::None && in.dst.mem.base >= 0) {
            const auto base = static_cast<std::uint8_t>(in.dst.mem.base);
            bool known = false;
            std::int64_t off = 0;
            if (base == kRsp) { known = true; off = -delta + in.dst.mem.disp; }
            else if (aliasValid[base]) { known = true; off = aliasOff[base] + in.dst.mem.disp; }
            if (known && notWritten(in.a.reg)) {
                bool done = false;
                for (int n = 0; n < 4 && !done; ++n) {
                    if (in.a.reg == kArgRegs[n] && off == 8 + 8 * n) {
                        kind[i] = FrameKind::HomeSpill;
                        fr.spilledArgs |= static_cast<std::uint8_t>(1u << n);
                        done = true;
                    }
                }
                if (!done && isCalleeSaved(in.a.reg) && off > 0) {
                    kind[i] = FrameKind::SaveReg;
                    saveReg(in.a.reg);
                    done = true;
                }
                if (done) continue;
            }
            if (base == kRsp) break;  // some other write to the stack: real code starts here
        }

        if (touchesRsp(in)) break;
        if (in.dst.kind == Operand::Kind::Reg) {
            written |= 1u << in.dst.reg;
            aliasValid[in.dst.reg] = false;
        }
    }

    fr.found = !fr.savedRegs.empty() || fr.reserved || fr.spilledArgs;
    if (!fr.found) {
        // Nothing worth reporting: leave every instruction as it is.
        std::fill(kind.begin(), kind.end(), FrameKind::None);
        fr.framePointer = false;
    }
}

void scanEpilogue(const Block& b, std::vector<FrameKind>& kind, const Frame& fr) {
    if (b.insts.empty()) return;
    const Inst& last = b.insts.back();
    if (!(last.op == Op::Ret || (last.op == Op::Jmp && last.external))) return;

    std::vector<std::uint8_t> restored;
    auto canRestore = [&](const Operand& dst) {
        return dst.kind == Operand::Kind::Reg && dst.size == 8 && !dst.high8 && contains(fr.savedRegs, dst.reg) &&
               !contains(restored, dst.reg);
    };

    for (std::size_t i = b.insts.size() - 1; i-- > 0;) {
        const Inst& in = b.insts[i];
        if (endsScan(in)) break;

        std::int64_t amount = 0;
        if (rspAdjust(in, amount)) {
            if (amount <= 0) break;
            // pop reg: the load of [rsp] and the add of 8 that follows it.
            if (amount == 8 && i > 0) {
                const Inst& ld = b.insts[i - 1];
                if (ld.op == Op::Load && plainMem(ld.a, kRsp) && ld.a.mem.disp == 0 && canRestore(ld.dst)) {
                    kind[i] = kind[i - 1] = FrameKind::RestoreReg;
                    restored.push_back(ld.dst.reg);
                    --i;
                    continue;
                }
            }
            kind[i] = FrameKind::FrameFree;
            continue;
        }
        if (in.op == Op::Load && canRestore(in.dst) &&
            (plainMem(in.a, kRsp) || (fr.framePointer && plainMem(in.a, kRbp)))) {
            kind[i] = FrameKind::RestoreReg;
            restored.push_back(in.dst.reg);
            continue;
        }
        if (fr.framePointer && isReg64(in.dst, kRsp) &&
            ((in.op == Op::Mov && isReg64(in.a, kRbp)) || (in.op == Op::Lea && plainMem(in.a, kRbp)))) {
            kind[i] = FrameKind::FrameFree;
            continue;
        }
        if (touchesRsp(in)) break;
    }
}

}  // namespace

Frame analyzeFrame(const Function& f) {
    Frame fr;
    for (const Block& b : f.blocks) fr.kind.emplace_back(b.insts.size(), FrameKind::None);
    if (f.blocks.empty()) return fr;
    scanPrologue(f, fr);
    if (fr.found)
        for (std::size_t bi = 0; bi < f.blocks.size(); ++bi) scanEpilogue(f.blocks[bi], fr.kind[bi], fr);
    return fr;
}

}  // namespace ir
