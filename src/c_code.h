#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ir.h"

// C-like code for one function, kept line by line together with where each line came from.
//
// The link back to the binary is by address, not by IR line number: passes that merge, move or
// delete IR instructions would invalidate line numbers, but `Inst::addr` stays valid. Every
// statement lists the addresses of the machine instructions it was made from; the sets of
// different statements may overlap (one instruction can produce several statements, and a
// statement that folds several instructions lists all of them).
//
// A pass that removes an instruction must not simply drop its address: fold it into a statement
// that stands for it (e.g. a "prologue" comment), so every instruction of the function stays
// reachable from some line.
namespace ccode {

struct Stmt {
    std::string text;                      // without indentation and without the trailing address comment
    std::vector<std::uint64_t> srcAddrs;   // sorted, unique
    int indent = 1;                        // nesting level; labels use 0
};

struct Function {
    std::uint64_t entry = 0;
    std::string name;
    std::vector<Stmt> lines;
};

// The baseline translation: one statement per IR instruction (a label per block), written in the
// IR's notation. Later passes rewrite this into real C while keeping `srcAddrs` up to date.
Function build(const ir::Function& f, const ir::Namer& namer = {});

// Adds `addrs` to the statement's sources, keeping them sorted and unique.
void addSources(Stmt& s, const std::vector<std::uint64_t>& addrs);

// Source text of the function. Each statement ends in "// <addresses>": one or two addresses are
// listed, more are written as the first..last. The address is the column the IR export uses, so
// a line can be looked up there.
std::string toString(const Function& f);

// Parses the address comment at the end of a line written by toString() back into the addresses
// it names (a range gives its two ends only). Empty if the line has none.
std::vector<std::uint64_t> parseSources(const std::string& line);

}  // namespace ccode
