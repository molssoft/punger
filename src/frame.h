#pragma once

#include <cstdint>
#include <vector>

#include "ir.h"

// Recognises the stack frame boilerplate of a function (Windows x64): the code at the start that
// saves registers and reserves stack, and the matching code before every return.
//
// Prologue (only looked for in the entry block): spills of rcx/rdx/r8/r9 into their home slots,
// push / save of callee-saved registers, `sub rsp, N`, `rbp = rsp` style frame pointer setup.
// Epilogue (before every Ret and every tail call): the reverse - frame release, pops / reloads of
// the saved registers, restoring rsp from rbp.
//
// The recognition is conservative. An instruction is only tagged when it matches one of those shapes
// exactly, and the scan stops at anything that can change the meaning of the stack (a call, an
// unrecognised write to rsp, ...). Instructions in between that do not touch the stack are left
// alone and untagged. Nothing here changes the IR: the tags say which instructions a later stage may
// replace with a summary, and `Frame` keeps the facts (what was saved, how much was reserved) that
// stack-relative addresses will need to be understood.
namespace ir {

enum class FrameKind : std::uint8_t {
    None,
    HomeSpill,   // [entry_rsp + 8/0x10/0x18/0x20] = rcx / rdx / r8 / r9
    SaveReg,     // push of a register, or a callee-saved register stored into the frame
    FrameAlloc,  // rsp -= N
    FramePtr,    // rbp = rsp (or rsp +- N) once rbp has been saved
    RestoreReg,  // pop / reload of a saved register (both instructions of a pop)
    FrameFree,   // rsp += N, or rsp = rbp
};

struct Frame {
    bool found = false;                    // a prologue was recognised
    std::vector<std::uint8_t> savedRegs;   // register numbers, in the order they are saved
    std::uint8_t spilledArgs = 0;          // bit n: argument n+1 (rcx, rdx, r8, r9) was spilled to its home slot
    std::uint64_t reserved = 0;            // bytes taken by `sub rsp, N`
    bool framePointer = false;             // rbp is set up as a frame pointer
    // kind[b][i] describes blocks[b].insts[i].
    std::vector<std::vector<FrameKind>> kind;

    FrameKind at(std::size_t block, std::size_t index) const {
        return block < kind.size() && index < kind[block].size() ? kind[block][index] : FrameKind::None;
    }
};

Frame analyzeFrame(const Function& f);

}  // namespace ir
