#pragma once

#include <cstdint>
#include <optional>

#include "ir.h"

class Analysis;
class Disassembly;

// Turns the x64 code of one function into IR (see ir.h).
//
// The function is found like the disassembly descent does it: from the entry, following
// fall-through, conditional and unconditional jumps, until the flow ends. A jump to the start
// of another known function is a tail call (Inst::external), not part of this function.
// A function is presumed not to run past the start of the next known function: the code is cut
// there, and a jump to or beyond it counts as a tail call.
// Instructions the lifter does not model become Op::Asm (the original instruction kept as text and bytes), so partial results are still usable.
//
// Modelled so far: mov / movzx / movsx / movsxd / lea, add / sub / and / or / xor / inc / dec /
// neg / not / imul / shifts, cmp / test, push / pop / leave, call / jmp / jcc / ret, setcc / cmovcc,
// nop and traps.
class Lifter {
public:
    // `imageBase` turns the RVAs of the analysis into the virtual addresses used in the IR.
    Lifter(const Disassembly& disassembly, const Analysis& analysis, std::uint64_t imageBase)
        : disassembly_(disassembly), analysis_(analysis), imageBase_(imageBase) {}

    // nullopt if there is no code at `rva`.
    std::optional<ir::Function> lift(std::uint32_t rva) const;

private:
    const Disassembly& disassembly_;
    const Analysis& analysis_;
    std::uint64_t imageBase_;
};
