#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// A small three-address intermediate representation for x64 code, the step between the
// disassembly and C. Not SSA: registers are plain variables that can be assigned many times;
// temporaries (tN) are assigned once.
//
// Conventions
//  - Addresses are virtual addresses (image base + RVA); `Inst::addr` is where the instruction
//    came from in the binary, so every IR line maps back to the disassembly.
//  - Registers are the 16 general purpose registers. An operand names a register and a width;
//    x64 partial-write rules are part of the operand's meaning: a write of 32 bits zero-extends
//    into the full register, a write of 8 or 16 bits keeps the rest. Reads truncate.
//  - Memory operands only appear in Load, Store, Lea, Call, JmpInd and Intrinsic. Everything else works on
//    registers, temporaries and immediates.
//  - idiv / div become a quotient and a remainder (SDiv + SRem, UDiv + URem) of the accumulator
//    by the divisor, then written to rax and rdx. This is only done when the block shows that rdx
//    is the sign extension of the accumulator (cdq / cqo / cwd right before idiv) or zero (before
//    div), so the dividend is the accumulator alone. Any other 16/32/64-bit division joins rdx:rax into
//    a double-width temporary first (Concat) and divides that. The 8-bit forms are not lifted (Op::Asm).
//  - Flags are lazy. Nothing materializes ZF/SF/CF/OF. An instruction that sets flags says so
//    in `Inst::flags`; a consumer (Br, SetCC, CMov) is resolved to a comparison on demand with
//    resolveCondition(), which looks back to the instruction that produced the flags.
namespace ir {

enum class Op : std::uint8_t {
    Mov,      // dst = a
    Load,     // dst = *(a)          a is a Mem operand; the width is dst's
    Store,    // *(dst) = a          dst is a Mem operand; the width is a's
    Lea,      // dst = address of a  a is a Mem operand
    Add, Sub, Mul, And, Or, Xor,  // dst = a op b
    Shl, Shr, Sar,                // dst = a shifted by b
    Rol, Ror,                     // dst = a rotated by b
    Adc, Sbb,                     // dst = a + b + CF, a - b - CF (the carry is not modelled)
    SDiv, UDiv, SRem, URem,       // dst = a / b, a % b, signed or unsigned (idiv / div, see below)
    FAdd, FSub, FMul, FDiv,       // dst = a op b on floating point scalars: an Xmm operand of size 4 (float) or 8 (double)
    MulHiU, MulHiS,               // dst = upper half of the double-width product a * b (one-operand mul / imul)
    Concat,                       // dst = a:b, a double-width value, a the upper half (rdx:rax before a division)
    Neg, Not,                     // dst = -a, ~a
    ZExt, SExt, Trunc,            // dst = a, widened (zero / sign) or narrowed to dst's width
    Cmp,      // flags = a - b        (no destination)
    Test,     // flags = a & b        (no destination)
    Bt,       // CF = bit b of a      (no destination; bt). `a` may be a Mem operand: a bit string at that address
    FCmp,     // flags = a ? b       (no destination; comisd / ucomisd and the single precision forms)
    SetCC,    // dst = cond ? 1 : 0
    CMov,     // if (cond) dst = a
    Jmp,      // goto target
    Br,       // if (cond) goto target, otherwise fall through to the next block
    JmpInd,   // goto *a              (jump tables, tail calls through a pointer)
    Call,     // call a               a is an Imm (direct), Reg, or Mem (indirect)
    Ret,
    Trap,     // int3 / ud2 / hlt: execution does not continue
    Nop,
    Intrinsic, // dst = text(a, b): cpuid, xgetbv, rdtsc, syscall, int N, bswap, bsf, bsr, tzcnt, lzcnt, popcnt, cmpxchg, xadd, rep stos / movs; the operands may be absent.
              // Without a dst it clobbers the argument registers and memory (syscall, int N, cpuid);
              // with one it is a function of `a` and `b`. When `a` is a Mem operand (cmpxchg, xadd) the
              // instruction also reads and writes it, and dst is read as well (the comparand / addend).
    Asm,      // not lifted: kept as it was. `text` is the instruction, `raw` its bytes in hex. It is assumed to
              // clobber the flags, the argument registers and memory.
};

enum class Cond : std::uint8_t { None, O, NO, B, AE, E, NE, BE, A, S, NS, P, NP, L, GE, LE, G };

// What an instruction does to the flags.
enum class FlagEffect : std::uint8_t {
    None,     // leaves them alone
    Compare,  // flags describe the comparison a ? b           (Cmp)
    Test,     // flags describe a & b, CF = OF = 0              (Test)
    Bit,      // CF is bit b of a, the others are not modelled  (Bt)
    FCompare, // ZF, PF, CF describe the floating point comparison a ? b (FCmp)
    Logic,    // flags describe the result, CF = OF = 0         (and, or, xor)
    Result,   // ZF and SF describe the result; add and sub also give CF / OF as for a compare / carry (add, sub, neg)
    ZeroSign, // ZF and SF describe the result; nothing else is modelled (inc, dec, shifts by a non-zero count)
    Clobber,  // flags are changed in a way that is not modelled (shifts, mul, calls, ...)
};

enum class Seg : std::uint8_t { None, Fs, Gs };

struct MemRef {
    std::int8_t base = -1;   // register number 0..15, -1 = none
    std::int8_t index = -1;
    std::uint8_t scale = 1;
    Seg seg = Seg::None;
    std::int64_t disp = 0;   // a rip-relative operand is turned into an absolute address here
};

struct Operand {
    enum class Kind : std::uint8_t { None, Reg, Imm, Temp, Mem, Xmm };
    Kind kind = Kind::None;
    std::uint8_t size = 0;   // bytes: 1, 2, 4 or 8
    bool high8 = false;      // Reg only: ah, ch, dh, bh
    std::uint8_t reg = 0;    // Xmm: register number, size 16 (all of it), 8 (a double, or the low 64 bits) or 4 (a float / the low 32 bits). Reg: 0 = rax, 1 = rcx, 2 = rdx, 3 = rbx, 4 = rsp, 5 = rbp, 6 = rsi, 7 = rdi, 8..15 = r8..r15
    std::uint32_t temp = 0;  // Temp: number
    std::int64_t imm = 0;    // Imm: the value, sign-extended from `size`
    MemRef mem;              // Mem

    static Operand makeReg(std::uint8_t r, std::uint8_t size, bool high8 = false) {
        Operand o; o.kind = Kind::Reg; o.reg = r; o.size = size; o.high8 = high8; return o;
    }
    static Operand makeImm(std::int64_t v, std::uint8_t size) {
        Operand o; o.kind = Kind::Imm; o.imm = v; o.size = size; return o;
    }
    static Operand makeTemp(std::uint32_t n, std::uint8_t size) {
        Operand o; o.kind = Kind::Temp; o.temp = n; o.size = size; return o;
    }
    static Operand makeXmm(std::uint8_t n, std::uint8_t size = 16) {
        Operand o; o.kind = Kind::Xmm; o.reg = n; o.size = size; return o;
    }
    static Operand makeMem(const MemRef& m, std::uint8_t size) {
        Operand o; o.kind = Kind::Mem; o.mem = m; o.size = size; return o;
    }

    bool isNone() const { return kind == Kind::None; }
};

struct Inst {
    Op op = Op::Nop;
    Cond cond = Cond::None;                // Br, SetCC, CMov
    FlagEffect flags = FlagEffect::None;
    Operand dst, a, b;
    std::uint64_t addr = 0;                // address of the machine instruction this came from
    std::uint64_t target = 0;              // Jmp, Br: the address jumped to
    bool external = false;                 // Jmp: target lies outside this function (a tail call)
    std::string text;                      // Asm: the original instruction; Intrinsic: its name
    std::string raw;                       // Asm: the instruction's bytes, "66 0F 73 D8 08"
};

// Straight-line code: entered at the top, left at the bottom. The last instruction is a
// Jmp / JmpInd / Ret / Trap, a Br (which falls through), or any instruction when the block
// simply runs into the next one (`fallthrough`).
struct Block {
    std::uint64_t start = 0;
    std::vector<Inst> insts;
    std::optional<std::uint64_t> fallthrough;  // start of the block that follows, if control can get there
};

// What a function takes, as far as the code shows (Windows x64 convention).
struct Signature {
    std::uint8_t regArgs = 0;                  // bit n: argument n+1 (rcx, rdx, r8, r9) is read before it is written
    std::vector<std::int64_t> stackArgs;       // sorted offsets from rsp at entry (>= 0x28) that are read
};

struct Function {
    std::uint64_t entry = 0;
    std::string name;
    std::vector<Block> blocks;                 // sorted by start; the first one is the entry
    std::uint32_t tempCount = 0;
    Signature signature;
    std::uint64_t nextEntry = 0;               // start of the next known function (0 = none); the code was cut there
};

// The result of resolving a flag consumer: "lhs rel rhs".
enum class Rel : std::uint8_t {
    Eq, Ne,
    ULt, UGe, ULe, UGt,
    SLt, SGe, SLe, SGt,
    AndZero, AndNonZero,   // (lhs & rhs) == 0 / != 0
    BitSet, BitClear,      // bit rhs of lhs is set / clear
    FEq, FNe, FLt, FGe, FLe, FGt,   // floating point comparisons (comisd; a NaN operand is not told apart)
    FUnordered, FOrdered,           // either operand is a NaN / neither is
    CmpxchgOk, CmpxchgFail,         // the cmpxchg whose flags these are stored (ZF set) / did not store
    Always, Never,
    Unknown,               // flags come from somewhere the IR does not know (other block, unmodelled op)
};

struct Condition {
    Rel rel = Rel::Unknown;
    Operand lhs, rhs;
    bool lhsPlusRhs = false;  // the left side is "lhs + rhs", the value before a `lhs -= rhs`
};

// Resolves the flag consumer `block.insts[index]` (Br, SetCC or CMov) to a comparison, by finding
// the instruction that set the flags. Gives Rel::Unknown when that is not possible: the producer
// is in another block, does not model the flags the condition needs, or one of its operands was
// overwritten before the consumer.
Condition resolveCondition(const Block& block, std::size_t index);
// Index of the instruction before `block.insts[index]` (a flag consumer) that set the flags it
// reads, or kNoProducer when they come from before the block.
constexpr std::size_t kNoProducer = static_cast<std::size_t>(-1);
std::size_t flagProducer(const Block& block, std::size_t index);
// The same for `f.blocks[bi].insts[index]`; when the flags are set before the block, also looks
// back through the blocks that lead into it: it resolves if every way in gives the same comparison
// (not in functions with indirect jumps, not past the entry, within a bounded search).
Condition resolveCondition(const Function& f, std::size_t bi, std::size_t index);

// One way the flags of a consumer can arrive: `f.blocks[block].insts[inst]` is the last flag
// producer on that path and `cond` the consumer's condition written in that producer's operands
// (valid right after the producer, whatever happens to the operands later).
struct FlagPath {
    std::size_t block = 0, inst = 0;
    Condition cond;
};

// For a consumer whose flags come from before its block and that resolveCondition() cannot
// resolve to one comparison, because the paths in have different producers: finds every producer
// the flags can come from. Empty unless every path ends in a producer the resolver understands
// (not in functions with indirect jumps, not past the entry, within a bounded search).
std::vector<FlagPath> resolveConditionPaths(const Function& f, std::size_t bi, std::size_t index);

// Finds the arguments of `f`: argument registers read before they are written on some path from
// the entry, and stack slots above the shadow space that are read. Only a lower bound: an argument
// the function ignores, or one passed on to a callee unchanged, cannot be seen.
Signature recoverSignature(const Function& f);

// --- printing ---

// Maps an address to a name for call and jump targets; may return an empty string.
using Namer = std::function<std::string(std::uint64_t)>;

const char* toString(Op op);
const char* toString(Cond c);
std::string toString(const Operand& o);
std::string toString(const Condition& c);
// One line, without the address column: "rax = rax + 0x28", "if (eax <s 10) goto 0x140001020".
std::string toString(const Block& block, std::size_t index, const Namer& namer = {});
// The same, with conditions resolved across blocks as resolveCondition(f, bi, index) does.
std::string toString(const Function& f, std::size_t bi, std::size_t index, const Namer& namer = {});
// The whole function, one instruction per line: "140001004   rax = rax + 5".
std::string toString(const Function& f, const Namer& namer = {});

}  // namespace ir
