#ifndef _WIN64
#error X64.17 code-generator tests must be compiled for Windows x64.
#endif
#include "../../std.h"
#include <cstdint>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "../../ex.h"
#include "../codegen_x64.h"
#include "../../assem_x64/assem_x64.h"

class TestModule : public Module {
public:
    struct Relocation { std::string symbol; int offset; bool relative; };
    std::vector<unsigned char> bytes;
    std::vector<std::string> symbols;
    std::vector<Relocation> relocations;
    struct FunctionUnwindRecord { int beginOffset; int endOffset; int frameBytes; };
    std::vector<FunctionUnwindRecord> functionUnwinds;

    void *link(Module *) { return 0; }
    bool createExe(const char *, const char *) { return false; }
    int getPC() { return static_cast<int>(bytes.size()); }
    void emit(int value) { bytes.push_back(static_cast<unsigned char>(value)); }
    void emitw(int value) { emit(value); emit(value >> 8); }
    void emitd(int value) { emitw(value); emit(value >> 16); }
    void emitx(void *data, int size) {
        const unsigned char *source = static_cast<const unsigned char *>(data);
        for (int i = 0; i < size; ++i) emit(source[i]);
    }
    bool addSymbol(const char *name, int) {
        for (std::size_t i = 0; i < symbols.size(); ++i) if (symbols[i] == name) return false;
        symbols.push_back(name);
        return true;
    }
    bool addReloc(const char *name, int offset, bool relative) {
        Relocation value = { name, offset, relative };
        relocations.push_back(value);
        return true;
    }
    bool addReloc64(const char *name, int offset, std::int64_t) {
        Relocation value = { name, offset, false };
        relocations.push_back(value);
        return true;
    }
    bool findSymbol(const char *, int *) { return false; }
#ifdef _WIN64
    bool addFunctionUnwind(int beginOffset, int endOffset, int frameBytes) {
        if (beginOffset < 0 || endOffset <= beginOffset ||
            frameBytes < 0 || (frameBytes & 15) != 0) return false;
        FunctionUnwindRecord record = { beginOffset, endOffset, frameBytes };
        functionUnwinds.push_back(record);
        return true;
    }
#endif
};

static TNode *localAddress(int offset) {
    return new TNode(IR_LOCAL, 0, 0, offset);
}

static TNode *floatConstant(float value) {
    union FloatBits { float f; int i; } bits;
    bits.f = value;
    TNode *node = new TNode(IR_CONST, 0, 0, bits.i);
    node->valueKind = TVK_FLOAT32;
    return node;
}

static TNode *localSlot(int offset, TNodeValueKind kind) {
    TNode *memory = new TNode(IR_MEM, localAddress(offset), 0);
    memory->valueKind = kind;
    return memory;
}

static TNode *argumentStore(TNode *value, int offset, TNodeValueKind kind) {
    TNode *argumentAddress = new TNode(IR_ARG, 0, 0, offset);
    TNode *destination = new TNode(IR_MEM, argumentAddress, 0);
    destination->valueKind = kind;
    return new TNode(IR_MOVE, value, destination);
}

static bool assembleOutput(const std::string &text, TestModule *module) {
    std::istringstream input(text);
    Assem_x64 assembler(input, module);
    try {
        assembler.assemble();
    } catch (const Ex &error) {
        std::cerr << "[FAIL] generated assembly rejected: " << error.ex << "\n";
        return false;
    }
    return !module->bytes.empty();
}

static std::size_t countOccurrences(const std::string &text, const std::string &needle) {
    if (needle.empty()) return 0;
    std::size_t count = 0;
    std::size_t position = 0;
    while ((position = text.find(needle, position)) != std::string::npos) {
        ++count;
        position += needle.size();
    }
    return count;
}

static bool containsBytes(const std::vector<unsigned char> &bytes,
                         const unsigned char *sequence, std::size_t length) {
    if (!sequence || !length || bytes.size() < length) return false;
    for (std::size_t i = 0; i + length <= bytes.size(); ++i) {
        std::size_t j = 0;
        while (j < length && bytes[i + j] == sequence[j]) ++j;
        if (j == length) return true;
    }
    return false;
}

static bool testIntegerLocalsAndArithmetic() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_integer_test", 8);

    codegen.code(new TNode(IR_MOVE, new TNode(IR_CONST, 0, 0, 42), localSlot(-4, TVK_INT32)));
    TNode *sum = new TNode(IR_ADD,
        new TNode(IR_MEM, localAddress(-4), 0),
        new TNode(IR_CONST, 0, 0, 7));
    sum->l->valueKind = TVK_INT32;
    sum->valueKind = TVK_INT32;
    codegen.code(new TNode(IR_MOVE, sum, localSlot(-8, TVK_INT32)));
    codegen.leave(0, 0);

    const std::string assembly = output.str();
    if (assembly.find("push rbp") == std::string::npos ||
        assembly.find("lea rax,[rbp-8]") == std::string::npos ||
        assembly.find("add eax,ecx") == std::string::npos ||
        assembly.find("mov rsp,rbp") == std::string::npos) {
        std::cerr << "[FAIL] integer local frame or arithmetic lowering\n";
        return false;
    }
    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    std::cout << "[PASS] integer locals, stack slots, and arithmetic lower to valid x64 bytes\n";
    return true;
}

static bool testIntegerHandleSlotsPreservePointerWidth() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_integer_handle_test", 4);

    TNode *handleCall = new TNode(IR_CALL,
        new TNode(IR_GLOBAL, 0, 0, "_native_handle_source"), 0, 0);
    handleCall->valueKind = TVK_INT32; // legacy runtime signature uses %
    codegen.code(new TNode(IR_MOVE, handleCall, localSlot(-4, TVK_INT32)));

    TNode *isNonNull = new TNode(IR_SETNE,
        localSlot(-4, TVK_INT32), new TNode(IR_CONST, 0, 0, 0));
    codegen.code(new TNode(IR_JUMPT, isNonNull, 0, "_x64_handle_nonnull"));
    codegen.label("_x64_handle_nonnull");

    TNode *arguments = argumentStore(localSlot(-4, TVK_INT32), 0, TVK_INT32);
    codegen.code(new TNode(IR_CALL,
        new TNode(IR_GLOBAL, 0, 0, "_native_handle_consumer"), arguments, 4));
    codegen.leave(0, 0);

    const std::string assembly = output.str();
    if (assembly.find("mov qword [r10],rax") == std::string::npos ||
        assembly.find("mov rax,qword [rax]") == std::string::npos ||
        assembly.find("cmp rax,rcx") == std::string::npos ||
        assembly.find("test rax,rax") == std::string::npos ||
        assembly.find("mov rcx,qword") == std::string::npos ||
        assembly.find("call _native_handle_consumer") == std::string::npos) {
        std::cerr << "[FAIL] legacy % handle was truncated in a scalar slot, comparison, or call\n";
        return false;
    }
    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    std::cout << "[PASS] legacy % handle slots preserve all 64 bits across store, test, and call\n";
    return true;
}

static bool testWindowsX64CallArguments() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_call_test", 4);

    TNode *arguments = new TNode(IR_SEQ,
        argumentStore(new TNode(IR_CONST, 0, 0, 11), 0, TVK_INT32),
        argumentStore(new TNode(IR_GLOBAL, 0, 0, "_global_pointer"), 4, TVK_POINTER));
    codegen.code(new TNode(IR_CALL, new TNode(IR_GLOBAL, 0, 0, "_external_call"), arguments, 8));
    codegen.leave(0, 0);

    const std::string assembly = output.str();
    if (assembly.find("sub rsp,32") == std::string::npos ||
        assembly.find("mov rcx,qword") == std::string::npos ||
        assembly.find("mov rdx,qword") == std::string::npos ||
        assembly.find("call _external_call") == std::string::npos ||
        assembly.find("add rsp,32") == std::string::npos) {
        std::cerr << "[FAIL] Windows x64 positional argument/shadow-space lowering\n";
        return false;
    }
    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    if (module.relocations.size() != 2 ||
        module.relocations[0].relative != true ||
        module.relocations[1].relative != false) {
        std::cerr << "[FAIL] expected RIP-relative and absolute64 call relocations\n";
        return false;
    }
    std::cout << "[PASS] Windows x64 register arguments, shadow space, and typed call relocation\n";
    return true;
}

static bool testStackArgumentAndParameterHomes() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    std::vector<TNodeValueKind> parameters;
    parameters.push_back(TVK_INT32);
    parameters.push_back(TVK_POINTER);
    parameters.push_back(TVK_INT32);
    parameters.push_back(TVK_INT32);
    parameters.push_back(TVK_POINTER);
    codegen.enter("_x64_five_parameter_test", 4, parameters);
    TNode *paramLoad = new TNode(IR_MEM, localAddress(24), 0);
    paramLoad->valueKind = TVK_POINTER;
    codegen.code(paramLoad);
    codegen.leave(0, 20);

    const std::string assembly = output.str();
    if (assembly.find("mov qword [rbp-") == std::string::npos ||
        assembly.find("mov rax,qword [rbp+48]") == std::string::npos) {
        std::cerr << "[FAIL] parameter home slots or fifth stack argument\n";
        return false;
    }
    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    std::cout << "[PASS] first four register parameters and fifth stack parameter are homed\n";
    return true;
}

static bool testDivisionAndBranchLabels() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_branch_test", 4);

    TNode *division = new TNode(IR_DIV,
        new TNode(IR_CONST, 0, 0, 100),
        new TNode(IR_CONST, 0, 0, 5));
    codegen.code(new TNode(IR_MOVE, division, localSlot(-4, TVK_INT32)));

    TNode *comparison = new TNode(IR_SETGE,
        new TNode(IR_MEM, localAddress(-4), 0),
        new TNode(IR_CONST, 0, 0, 10));
    comparison->l->valueKind = TVK_INT32;
    codegen.code(new TNode(IR_JUMPT, comparison, 0, "_x64_true"));
    codegen.label("_x64_true");
    codegen.leave(0, 0);

    const std::string assembly = output.str();
    if (assembly.find("cdq") == std::string::npos ||
        assembly.find("idiv ecx") == std::string::npos ||
        assembly.find("jge __x64_cmp_true_") == std::string::npos ||
        assembly.find("jnz _x64_true") == std::string::npos) {
        std::cerr << "[FAIL] division or conditional branch lowering\n";
        return false;
    }
    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    std::cout << "[PASS] signed division, comparisons, and conditional branches\n";
    return true;
}

static bool testVariableCountShifts() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_variable_shifts", 20);

    const int operations[] = { IR_SHL, IR_SHR, IR_SAR };
    const char *instructions[] = { "shl eax,cl", "shr eax,cl", "sar eax,cl" };
    for (int i = 0; i < 3; ++i) {
        TNode *shift = new TNode(operations[i], localSlot(-4, TVK_INT32),
                                 localSlot(-8, TVK_INT32));
        codegen.code(new TNode(IR_MOVE, shift, localSlot(-12 - i * 4, TVK_INT32)));
    }
    codegen.leave(0, 0);

    const std::string assembly = output.str();
    for (int i = 0; i < 3; ++i) {
        if (assembly.find(instructions[i]) == std::string::npos) {
            std::cerr << "[FAIL] variable-count shift lowering for " << instructions[i] << '\n';
            return false;
        }
    }
    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    std::cout << "[PASS] variable-count SHL, SHR, and SAR use CL and assemble\n";
    return true;
}

static bool testFloatArithmeticComparisonsAndConversions() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_float_ops", 16);

    TNode *product = new TNode(IR_FMUL, floatConstant(2.0f), floatConstant(3.0f));
    TNode *sum = new TNode(IR_FADD, floatConstant(1.25f), product);
    TNode *difference = new TNode(IR_FSUB, sum, floatConstant(1.0f));
    TNode *quotient = new TNode(IR_FDIV, difference, floatConstant(2.0f));
    codegen.code(new TNode(IR_MOVE, quotient, localSlot(-4, TVK_FLOAT32)));
    codegen.code(new TNode(IR_MOVE,
        new TNode(IR_FNEG, localSlot(-4, TVK_FLOAT32), 0), localSlot(-8, TVK_FLOAT32)));
    codegen.code(new TNode(IR_MOVE,
        new TNode(IR_FCAST, new TNode(IR_CONST, 0, 0, 7), 0), localSlot(-12, TVK_FLOAT32)));
    codegen.code(new TNode(IR_MOVE,
        new TNode(IR_CAST, localSlot(-4, TVK_FLOAT32), 0), localSlot(-16, TVK_INT32)));
    const int floatComparisons[] = {
        IR_FSETLT, IR_FSETLE, IR_FSETGT, IR_FSETGE, IR_FSETEQ, IR_FSETNE
    };
    for (int i = 0; i < 6; ++i) {
        const std::string label = std::string("_x64_float_compare_") + std::to_string(i);
        TNode *comparison = new TNode(floatComparisons[i],
            localSlot(-4, TVK_FLOAT32), floatConstant(7.0f));
        codegen.code(new TNode(IR_JUMPT, comparison, 0, label));
        codegen.label(label);
    }
    codegen.leave(0, 0);

    const std::string assembly = output.str();
    if (assembly.find("addss xmm1,xmm0") == std::string::npos ||
        assembly.find("subss xmm1,xmm0") == std::string::npos ||
        assembly.find("mulss xmm1,xmm0") == std::string::npos ||
        assembly.find("divss xmm1,xmm0") == std::string::npos ||
        assembly.find("movss dword [r10],xmm0") == std::string::npos ||
        assembly.find("cvtsi2ss xmm0,eax") == std::string::npos ||
        assembly.find("cvttss2si eax,xmm0") == std::string::npos ||
        assembly.find("ucomiss xmm1,xmm0") == std::string::npos ||
        assembly.find("jb __x64_fcmp_true_") == std::string::npos ||
        assembly.find("jbe __x64_fcmp_true_") == std::string::npos ||
        assembly.find("ja __x64_fcmp_true_") == std::string::npos ||
        assembly.find("jae __x64_fcmp_true_") == std::string::npos ||
        assembly.find("je __x64_fcmp_true_") == std::string::npos ||
        assembly.find("jne __x64_fcmp_true_") == std::string::npos ||
        assembly.find("jp __x64_fcmp_") == std::string::npos) {
        std::cerr << "[FAIL] float arithmetic, comparison, storage, or conversions were not lowered\n";
        return false;
    }
    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    const unsigned char addssBytes[] = { 0xF3, 0x0F, 0x58, 0xC8 };
    const unsigned char movdBytes[] = { 0x66, 0x0F, 0x6E, 0xC0 };
    const unsigned char cvtsiBytes[] = { 0xF3, 0x0F, 0x2A, 0xC0 };
    const unsigned char cvttBytes[] = { 0xF3, 0x0F, 0x2C, 0xC0 };
    if (!containsBytes(module.bytes, addssBytes, sizeof(addssBytes)) ||
        !containsBytes(module.bytes, movdBytes, sizeof(movdBytes)) ||
        !containsBytes(module.bytes, cvtsiBytes, sizeof(cvtsiBytes)) ||
        !containsBytes(module.bytes, cvttBytes, sizeof(cvttBytes))) {
        std::cerr << "[FAIL] SSE opcode bytes do not match the required x64 encodings\n";
        return false;
    }
    std::cout << "[PASS] float storage, SSE arithmetic, comparisons, and int conversions assemble\n";
    return true;
}


static bool testPointerArithmeticUsesSignExtension() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_pointer_math_test", 4);
    TNode *pointerValue = new TNode(IR_MEM, localAddress(-4), 0);
    pointerValue->valueKind = TVK_POINTER;
    TNode *pointerAdd = new TNode(IR_ADD, pointerValue, new TNode(IR_CONST, 0, 0, -12));
    pointerAdd->valueKind = TVK_ADDRESS;
    codegen.code(pointerAdd);
    codegen.leave(0, 0);

    const std::string assembly = output.str();
    if (assembly.find("movsxd rcx,eax") == std::string::npos ||
        assembly.find("add rax,rcx") == std::string::npos) {
        std::cerr << "[FAIL] pointer arithmetic did not sign-extend the 32-bit offset\n";
        return false;
    }
    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    std::cout << "[PASS] pointer arithmetic sign-extends 32-bit offsets before 64-bit addition\n";
    return true;
}

static bool testIndirectCallAndCleanupPreservesReturn() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_cleanup_test", 4);

    codegen.code(new TNode(IR_RETURN, new TNode(IR_CONST, 0, 0, 123), 0, "_x64_cleanup_leave"));
    codegen.label("_x64_cleanup_leave");

    TNode *functionPointer = new TNode(IR_MEM,
        new TNode(IR_GLOBAL, 0, 0, "_function_pointer"), 0);
    functionPointer->valueKind = TVK_POINTER;
    TNode *indirectCall = new TNode(IR_CALL, functionPointer, 0, 0);
    codegen.leave(indirectCall, 0);

    const std::string assembly = output.str();
    if (assembly.find("mov qword [rbp-") == std::string::npos ||
        assembly.find("call r10") == std::string::npos ||
        assembly.find("mov rax,qword [rbp-") == std::string::npos) {
        std::cerr << "[FAIL] indirect calls or return-value preservation around cleanup\n";
        return false;
    }
    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    std::cout << "[PASS] indirect calls use a 64-bit register and cleanup preserves RAX\n";
    return true;
}

static bool testPointerDataZeroInitialization() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.p_data("0", "_global_pointer");
    codegen.flush();
    const std::string assembly = output.str();
    if (assembly.find("_global_pointer") == std::string::npos ||
        assembly.find(".dq 0") == std::string::npos) {
        std::cerr << "[FAIL] 64-bit pointer zero-initialization directive\n";
        return false;
    }
    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    std::cout << "[PASS] pointer globals reserve eight bytes\n";
    return true;
}


static bool testChainedLocalInitialization() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_init_chain", 8);
    TNode *firstMove = new TNode(IR_MOVE,
        new TNode(IR_CONST, 0, 0, 0), localSlot(-4, TVK_INT32));
    TNode *secondMove = new TNode(IR_MOVE,
        firstMove, localSlot(-8, TVK_INT32));
    codegen.code(secondMove);
    codegen.leave(0, 0);

    const std::string assembly = output.str();
    const std::size_t firstStore = assembly.find("mov qword [r10],rax");
    const std::size_t secondStore = assembly.find("mov qword [r10],rax", firstStore + 1);
    if (firstStore == std::string::npos || secondStore == std::string::npos) {
        std::cerr << "[FAIL] chained local initialization did not emit both stores\n";
        return false;
    }
    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    std::cout << "[PASS] nested IR_MOVE initialization evaluates prior stores in order\n";
    return true;
}

static bool testAbsoluteSymbolPointerDataUsesAbs64Relocation() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.p_data("_some_symbol", "_pointer_table_entry");
    codegen.flush();

    const std::string assembly = output.str();
    if (assembly.find("_pointer_table_entry") == std::string::npos ||
        assembly.find(".dq _some_symbol") == std::string::npos) {
        std::cerr << "[FAIL] symbolic pointer data was not emitted as a qword\n";
        return false;
    }

    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    if (module.relocations.size() != 1 || module.relocations[0].relative) {
        std::cerr << "[FAIL] symbolic pointer data did not produce an ABS64 relocation\n";
        return false;
    }
    std::cout << "[PASS] symbolic pointer data emits an ABS64 relocation\n";
    return true;
}

static bool testMixedFloatCallsAndFloatFunctionAbi() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_mixed_float_call", 8);
    TNode *arguments = new TNode(IR_SEQ,
        argumentStore(new TNode(IR_CONST, 0, 0, 17), 0, TVK_INT32),
        new TNode(IR_SEQ,
            argumentStore(floatConstant(1.5f), 4, TVK_FLOAT32),
            new TNode(IR_SEQ,
                argumentStore(new TNode(IR_GLOBAL, 0, 0, "_pointer_argument"), 8, TVK_POINTER),
                new TNode(IR_SEQ,
                    argumentStore(floatConstant(2.5f), 12, TVK_FLOAT32),
                    new TNode(IR_SEQ,
                        argumentStore(floatConstant(3.5f), 16, TVK_FLOAT32),
                        argumentStore(new TNode(IR_CONST, 0, 0, 23), 20, TVK_INT32))))));
    TNode *mixedCall = new TNode(IR_FCALL,
        new TNode(IR_GLOBAL, 0, 0, "_mixed_float_pointer_call"), arguments, 24);
    mixedCall->valueKind = TVK_FLOAT32;
    codegen.code(new TNode(IR_MOVE, mixedCall, localSlot(-4, TVK_FLOAT32)));
    codegen.leave(0, 0);

    std::ostringstream functionOutput;
    Codegen_x64 functionCodegen(functionOutput, false);
    std::vector<TNodeValueKind> parameters;
    parameters.push_back(TVK_INT32);
    parameters.push_back(TVK_FLOAT32);
    parameters.push_back(TVK_POINTER);
    parameters.push_back(TVK_FLOAT32);
    parameters.push_back(TVK_FLOAT32);
    functionCodegen.enter("_x64_float_function", 4, parameters, TVK_FLOAT32);
    TNode *fifthParameter = new TNode(IR_MEM, localAddress(36), 0);
    fifthParameter->valueKind = TVK_FLOAT32;
    functionCodegen.code(new TNode(IR_FRETURN, fifthParameter, 0, "_x64_float_leave"));
    functionCodegen.label("_x64_float_leave");
    functionCodegen.leave(new TNode(IR_CALL,
        new TNode(IR_GLOBAL, 0, 0, "_float_cleanup"), 0, 0), 20);

    const std::string assembly = output.str();
    const std::string functionAssembly = functionOutput.str();
    if (assembly.find("mov rcx,qword") == std::string::npos ||
        assembly.find("movss xmm1,dword") == std::string::npos ||
        assembly.find("mov r8,qword") == std::string::npos ||
        assembly.find("movss xmm3,dword") == std::string::npos ||
        assembly.find("mov dword [rsp+32],eax") == std::string::npos ||
        assembly.find("mov qword [rsp+40],rax") == std::string::npos ||
        assembly.find("sub rsp,48") == std::string::npos ||
        assembly.find("call _mixed_float_pointer_call") == std::string::npos ||
        functionAssembly.find("movss dword [rbp-") == std::string::npos ||
        functionAssembly.find("movss xmm4,dword [rbp+48]") == std::string::npos ||
        functionAssembly.find("call _float_cleanup") == std::string::npos ||
        functionAssembly.find("movss xmm0,dword [rbp-") == std::string::npos) {
        std::cerr << "[FAIL] mixed positional float ABI, stack spill, or float return lowering\n";
        return false;
    }
    TestModule callModule;
    TestModule functionModule;
    if (!assembleOutput(assembly, &callModule)) return false;
    if (!assembleOutput(functionAssembly, &functionModule)) return false;
    std::cout << "[PASS] mixed XMM/GPR calls, stack spills, float parameters/returns, and cleanup\n";
    return true;
}

static bool testDebugCodeGenerationIsEnabled() {
    std::ostringstream output;
    try {
        Codegen_x64 codegen(output, true);
        codegen.enter("_x64_debug_test", 8);
        codegen.code(new TNode(IR_CALL, new TNode(IR_GLOBAL, 0, 0, "_bbDebugStmt"), 0, 0));
        TNode *checkedIndex = new TNode(IR_JUMPGE, localSlot(-4, TVK_INT32),
                                        new TNode(IR_CONST, 0, 0, 10), "_x64_debug_bounds");
        codegen.code(new TNode(IR_MOVE, checkedIndex, localSlot(-8, TVK_INT32)));
        codegen.label("_x64_debug_bounds");
        TNode *nullCheck = new TNode(IR_JUMPF, localSlot(-4, TVK_POINTER), 0, "_x64_debug_null");
        codegen.code(new TNode(IR_MOVE, nullCheck, localSlot(-8, TVK_INT32)));
        codegen.label("_x64_debug_null");
        codegen.leave(0, 0);
        if (output.str().find("jge _x64_debug_bounds") == std::string::npos ||
            output.str().find("jz _x64_debug_null") == std::string::npos) {
            std::cerr << "[FAIL] debug bounds/null-check expressions did not branch to trap labels\n";
            return false;
        }
        TestModule module;
        if (!assembleOutput(output.str(), &module)) return false;
        std::cout << "[PASS] debug-enabled x64 code generation and runtime call assemble\n";
        return true;
    } catch (const Ex &error) {
        std::cerr << "[FAIL] x64 debug code generation threw: " << error.ex << '\n';
        return false;
    }
}

static bool testSequenceValueDoesNotExecuteSideEffectsTwice() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_seq_value_test", 8);

    TNode *store = new TNode(IR_MOVE, new TNode(IR_CONST, 0, 0, 5), localSlot(-4, TVK_INT32));
    TNode *sequence = new TNode(IR_SEQ, store, 0);
    codegen.code(new TNode(IR_MOVE, sequence, localSlot(-8, TVK_INT32)));
    codegen.leave(0, 0);

    const std::string assembly = output.str();
    const std::string storeInstruction = "mov qword [r10],rax";
    const std::size_t first = assembly.find(storeInstruction);
    const std::size_t second = assembly.find(storeInstruction, first == std::string::npos ? 0 : first + 1);
    // One store belongs to the nested IR_MOVE. The outer IR_MOVE stores the
    // IR_SEQ's intentionally undefined/zero value into its own destination.
    if (first == std::string::npos || second == std::string::npos) {
        std::cerr << "[FAIL] IR_SEQ value evaluation did not preserve single execution\n";
        return false;
    }
    const std::size_t third = assembly.find(storeInstruction, second + 1);
    if (third != std::string::npos) {
        std::cerr << "[FAIL] IR_SEQ side effect was executed more than once\n";
        return false;
    }
    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    std::cout << "[PASS] side-effect-only IR_SEQ evaluates its child once\n";
    return true;
}

static bool testNestedGosubUsesAlignedContinuationSlots() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_nested_gosub_test", 0);

    // Main -> outer GOSUB -> inner GOSUB -> runtime function call.
    codegen.code(new TNode(IR_JSR, 0, 0, "_x64_gosub_outer"));
    codegen.code(new TNode(IR_RETURN_VOID, 0, 0, "_x64_gosub_exit"));

    codegen.label("_x64_gosub_outer");
    codegen.code(new TNode(IR_JSR, 0, 0, "_x64_gosub_inner"));
    codegen.code(new TNode(IR_RET, 0, 0));

    codegen.label("_x64_gosub_inner");
    codegen.code(new TNode(IR_CALL,
        new TNode(IR_GLOBAL, 0, 0, "_external_gosub_call"), 0, 0));
    codegen.code(new TNode(IR_RET, 0, 0));

    codegen.label("_x64_gosub_exit");
    codegen.leave(0, 0);

    const std::string assembly = output.str();
    if (countOccurrences(assembly, "\tsub rsp,16\n") != 2 ||
        countOccurrences(assembly, "\tmov qword [rsp+8],rax\n") != 2 ||
        countOccurrences(assembly, "\tmov r11,qword [rsp+8]\n") != 2 ||
        countOccurrences(assembly, "\tadd rsp,16\n") != 2 ||
        countOccurrences(assembly, "\tjmp r11\n") != 2 ||
        assembly.find("\tcall _x64_gosub_outer\n") != std::string::npos ||
        assembly.find("\tcall _x64_gosub_inner\n") != std::string::npos) {
        std::cerr << "[FAIL] nested GOSUB did not use two balanced 16-byte continuation slots\n";
        return false;
    }

    const std::size_t outerReserve = assembly.find("\tsub rsp,16\n");
    const std::size_t outerStore = assembly.find("\tmov qword [rsp+8],rax\n", outerReserve);
    const std::size_t outerJump = assembly.find("\tjmp _x64_gosub_outer\n", outerStore);
    const std::size_t innerReserve = assembly.find("\tsub rsp,16\n", outerJump);
    const std::size_t innerStore = assembly.find("\tmov qword [rsp+8],rax\n", innerReserve);
    const std::size_t innerJump = assembly.find("\tjmp _x64_gosub_inner\n", innerStore);
    const std::size_t callReserve = assembly.find("\tsub rsp,32\n", innerJump);
    const std::size_t externalCall = assembly.find("\tcall _external_gosub_call\n", callReserve);
    const std::size_t callRelease = assembly.find("\tadd rsp,32\n", externalCall);
    const std::size_t innerRestore = assembly.find("\tmov r11,qword [rsp+8]\n", callRelease);
    const std::size_t innerStackRestore = assembly.find("\tadd rsp,16\n", innerRestore);
    const std::size_t innerReturnJump = assembly.find("\tjmp r11\n", innerStackRestore);
    if (outerReserve == std::string::npos || outerStore == std::string::npos ||
        outerJump == std::string::npos || innerReserve == std::string::npos ||
        innerStore == std::string::npos || innerJump == std::string::npos ||
        callReserve == std::string::npos || externalCall == std::string::npos ||
        callRelease == std::string::npos || innerRestore == std::string::npos ||
        innerStackRestore == std::string::npos || innerReturnJump == std::string::npos ||
        !(outerReserve < outerStore && outerStore < outerJump &&
          outerJump < innerReserve && innerReserve < innerStore &&
          innerStore < innerJump && innerJump < callReserve &&
          callReserve < externalCall && externalCall < callRelease &&
          callRelease < innerRestore && innerRestore < innerStackRestore &&
          innerStackRestore < innerReturnJump)) {
        std::cerr << "[FAIL] GOSUB stack reservations or runtime-call shadow space are out of order\n";
        return false;
    }

    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    if (module.functionUnwinds.size() != 1 ||
        module.functionUnwinds[0].beginOffset < 0 ||
        module.functionUnwinds[0].endOffset <= module.functionUnwinds[0].beginOffset ||
        (module.functionUnwinds[0].frameBytes & 15) != 0) {
        std::cerr << "[FAIL] generated function did not register valid x64 unwind metadata\n";
        return false;
    }

    std::cout << "[PASS] nested GOSUB keeps call-site alignment and registers unwind metadata\n";
    return true;
}

static bool testVoidFunctionReturnJumpsToEpilogue() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_void_return", 0);
    codegen.code(new TNode(IR_RETURN_VOID, 0, 0, "_x64_void_leave"));
    codegen.label("_x64_void_leave");
    codegen.leave(0, 0);
    const std::string assembly = output.str();
    if (assembly.find("jmp _x64_void_leave") == std::string::npos ||
        assembly.find("mov rsp,rbp") == std::string::npos ||
        assembly.find("pop rbp") == std::string::npos) {
        std::cerr << "[FAIL] void return bypasses native x64 epilogue\n";
        return false;
    }
    TestModule module;
    if (!assembleOutput(assembly, &module)) return false;
    std::cout << "[PASS] void function return reaches the x64 epilogue\n";
    return true;
}

int main() {
    std::cout.setf(std::ios::unitbuf);
    const bool a = testIntegerLocalsAndArithmetic();
    const bool b = testIntegerHandleSlotsPreservePointerWidth();
    const bool c = testWindowsX64CallArguments();
    const bool d = testStackArgumentAndParameterHomes();
    const bool e = testDivisionAndBranchLabels();
    const bool f = testFloatArithmeticComparisonsAndConversions();
    const bool g = testPointerArithmeticUsesSignExtension();
    const bool h = testIndirectCallAndCleanupPreservesReturn();
    const bool i = testPointerDataZeroInitialization();
    const bool j = testChainedLocalInitialization();
    const bool k = testVoidFunctionReturnJumpsToEpilogue();
    const bool l = testSequenceValueDoesNotExecuteSideEffectsTwice();
    const bool m = testAbsoluteSymbolPointerDataUsesAbs64Relocation();
    const bool n = testMixedFloatCallsAndFloatFunctionAbi();
    const bool o = testDebugCodeGenerationIsEnabled();
    const bool p = testNestedGosubUsesAlignedContinuationSlots();
    const bool q = testVariableCountShifts();
    if (!(a && b && c && d && e && f && g && h && i && j && k && l && m && n && o && p && q)) return 1;
    std::cout << "All X64.17 code generator regression tests passed.\n";
    return 0;
}
