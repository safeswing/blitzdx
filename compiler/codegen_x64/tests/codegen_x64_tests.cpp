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
};

static TNode *localAddress(int offset) {
    return new TNode(IR_LOCAL, 0, 0, offset);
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
    if (assembly.find("mov dword [rbp-") == std::string::npos ||
        assembly.find("mov qword [rbp-") == std::string::npos ||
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

static bool testRejectsUnsupportedFloatArithmetic() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    codegen.enter("_x64_float_rejection", 0);
    TNode *floatNode = new TNode(IR_FADD,
        new TNode(IR_CONST, 0, 0, 0x3f800000),
        new TNode(IR_CONST, 0, 0, 0x40000000));
    try {
        codegen.code(floatNode);
    } catch (const Ex &error) {
        codegen.leave(0, 0);
        if (std::string(error.ex).find("floating-point") == std::string::npos) {
            std::cerr << "[FAIL] unsupported float error was not explicit\n";
            return false;
        }
        std::cout << "[PASS] floating-point arithmetic fails explicitly instead of emitting incorrect code\n";
        return true;
    }
    std::cerr << "[FAIL] unsupported float arithmetic was accepted\n";
    return false;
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
    const std::size_t firstStore = assembly.find("mov dword [r10],eax");
    const std::size_t secondStore = assembly.find("mov dword [r10],eax", firstStore + 1);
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
    if (assembly.find("_pointer_table_entry:") == std::string::npos ||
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

static bool testFloatParametersAreRejected() {
    std::ostringstream output;
    Codegen_x64 codegen(output, false);
    std::vector<TNodeValueKind> parameters(1, TVK_FLOAT32);
    try {
        codegen.enter("_x64_float_parameter_test", 0, parameters);
    } catch (const Ex &error) {
        if (std::string(error.ex).find("floating-point function parameters") == std::string::npos) {
            std::cerr << "[FAIL] float parameter rejection was not explicit\n";
            return false;
        }
        std::cout << "[PASS] floating-point parameters are rejected until XMM argument lowering exists\n";
        return true;
    }
    std::cerr << "[FAIL] unsupported floating-point parameter was accepted\n";
    return false;
}

static bool testDebugCompilationIsRejected() {
    std::ostringstream output;
    try {
        Codegen_x64 codegen(output, true);
    } catch (const Ex &error) {
        if (std::string(error.ex).find("debug builds are disabled") == std::string::npos) {
            std::cerr << "[FAIL] debug compilation rejection was not explicit\n";
            return false;
        }
        std::cout << "[PASS] debugger-enabled compilation is rejected until PE32+ debugger metadata is ready\n";
        return true;
    }
    std::cerr << "[FAIL] unsupported debug compilation was accepted\n";
    return false;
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
    const std::string storeInstruction = "mov dword [r10],eax";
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
    const bool a = testIntegerLocalsAndArithmetic();
    const bool b = testWindowsX64CallArguments();
    const bool c = testStackArgumentAndParameterHomes();
    const bool d = testDivisionAndBranchLabels();
    const bool e = testRejectsUnsupportedFloatArithmetic();
    const bool f = testPointerArithmeticUsesSignExtension();
    const bool g = testIndirectCallAndCleanupPreservesReturn();
    const bool h = testPointerDataZeroInitialization();
    const bool i = testChainedLocalInitialization();
    const bool j = testVoidFunctionReturnJumpsToEpilogue();
    const bool k = testSequenceValueDoesNotExecuteSideEffectsTwice();
    const bool l = testAbsoluteSymbolPointerDataUsesAbs64Relocation();
    const bool m = testFloatParametersAreRejected();
    const bool n = testDebugCompilationIsRejected();
    if (!(a && b && c && d && e && f && g && h && i && j && k && l && m && n)) return 1;
    std::cout << "All X64.15 code generator tests passed.\n";
    return 0;
}
