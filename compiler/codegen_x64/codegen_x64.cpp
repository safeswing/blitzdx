#include "../std.h"
#include "../ex.h"
#include "codegen_x64.h"

Codegen_x64::Codegen_x64(std::ostream &out, bool debug)
    : Codegen(out, debug) {
}

void Codegen_x64::notImplemented() const {
    throw Ex("The x64 code generator is not implemented yet. X64.1 establishes the architecture-specific compiler boundary; x64 code emission is not enabled.");
}

void Codegen_x64::enter(const std::string &, int) { notImplemented(); }
void Codegen_x64::code(TNode *) { notImplemented(); }
void Codegen_x64::leave(TNode *, int) { notImplemented(); }
void Codegen_x64::label(const std::string &) { notImplemented(); }
void Codegen_x64::i_data(int, const std::string &) { notImplemented(); }
void Codegen_x64::s_data(const std::string &, const std::string &) { notImplemented(); }
void Codegen_x64::p_data(const std::string &, const std::string &) { notImplemented(); }
void Codegen_x64::align_data(int) { notImplemented(); }
void Codegen_x64::flush() { notImplemented(); }
