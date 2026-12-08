#include "../std.h"
#include "../ex.h"
#include "assem_x64.h"

Assem_x64::Assem_x64(std::istream &in, Module *mod)
    : Assem(in, mod) {
}

void Assem_x64::assemble() {
    throw Ex("The x64 assembler backend is not implemented yet. X64.1 establishes the architecture-specific compiler boundary; x64 code emission is not enabled.");
}
