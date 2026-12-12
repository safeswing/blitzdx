#include "../../std.h"
#include "../../ex.h"
#include "../assem_x64.h"

#include <cstdint>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

class TestModule : public Module {
public:
    struct RelocationRecord {
        std::string symbol;
        int offset;
        bool relative;
    };

    std::vector<unsigned char> data;
    std::map<std::string, int> symbols;
    std::vector<RelocationRecord> relocations;

    void *link(Module *) { return 0; }
    bool createExe(const char *, const char *) { return false; }
    int getPC() { return static_cast<int>(data.size()); }
    void emit(int value) { data.push_back(static_cast<unsigned char>(value)); }
    void emitw(int value) { emit(value); emit(value >> 8); }
    void emitd(int value) { emitw(value); emitw(value >> 16); }
    void emitx(void *memory, int size) {
        const unsigned char *bytes = static_cast<const unsigned char *>(memory);
        for (int i = 0; i < size; ++i) emit(bytes[i]);
    }
    bool addSymbol(const char *name, int pc) {
        return symbols.insert(std::make_pair(std::string(name), pc)).second;
    }
    bool addReloc(const char *name, int pc, bool relative) {
        RelocationRecord record = { name, pc, relative };
        relocations.push_back(record);
        return true;
    }
    bool addReloc64(const char *name, int pc, std::int64_t) {
        RelocationRecord record = { name, pc, false };
        relocations.push_back(record);
        return true;
    }
    bool findSymbol(const char *name, int *pc) {
        std::map<std::string, int>::iterator found = symbols.find(name);
        if (found == symbols.end()) return false;
        *pc = found->second;
        return true;
    }
};

static bool testAssemblyAndRelocations() {
    std::istringstream input(
        "entry:\n"
        "\tmov rax, 0x1122334455667788\n"
        "\tmov [rsp+8], rax\n"
        "\tlea r9, [rip+global_data]\n"
        "\tcall external_func\n"
        "\tjz entry\n"
        "\t.db \"DX64\",0\n"
        "\t.align 16\n"
        "\tret\n");
    TestModule module;
    Assem_x64 assembler(input, &module);
    assembler.assemble();

    if (module.symbols.find("entry") == module.symbols.end() || module.symbols["entry"] != 0) {
        std::cerr << "[FAIL] entry label\n";
        return false;
    }
    if (module.relocations.size() != 3 ||
        module.relocations[0].symbol != "global_data" ||
        module.relocations[1].symbol != "external_func" ||
        module.relocations[2].symbol != "entry") {
        std::cerr << "[FAIL] assembler relocation collection\n";
        return false;
    }
    if (!module.relocations[0].relative ||
        module.relocations[1].relative ||
        !module.relocations[2].relative) {
        std::cerr << "[FAIL] expected rel32, abs64, rel32 relocation kinds\n";
        return false;
    }
    if (module.data.empty() || module.data.back() != 0xC3 || module.data.size() != 49) {
        std::cerr << "[FAIL] emitted code/data or .align result\n";
        return false;
    }
    std::cout << "[PASS] assembler labels, typed relocations, directives, and instruction stream\n";
    return true;
}



static bool testAbsoluteQwordSymbolRelocation() {
    std::istringstream input(
        "pointer_table_entry:\n"
        "\t.dq external_data\n"
        "target:\n"
        "\tret\n");
    TestModule module;
    Assem_x64 assembler(input, &module);
    assembler.assemble();
    if (module.relocations.size() != 1 || module.relocations[0].relative ||
        module.relocations[0].symbol != "external_data" || module.relocations[0].offset != 0 ||
        module.data.size() != 9) {
        std::cerr << "[FAIL] .dq symbol must emit one ABS64 relocation\n";
        return false;
    }
    std::cout << "[PASS] .dq symbol emits an ABS64 relocation\n";
    return true;
}

static bool testNumericRipDisplacement() {
    std::istringstream input("\tmov rax, [rip+8]\n\tret\n");
    TestModule module;
    Assem_x64 assembler(input, &module);
    assembler.assemble();
    if (module.data.size() != 8 || module.data[0] != 0x48 ||
        module.data[1] != 0x8B || module.data[2] != 0x05 ||
        module.data[3] != 0x08 || !module.relocations.empty()) {
        std::cerr << "[FAIL] numeric RIP-relative displacement\n";
        return false;
    }
    std::cout << "[PASS] numeric RIP-relative displacement is not relocated\n";
    return true;
}

static bool testRejectsRspAsIndex() {
    std::istringstream input("\tmov rax, [rsp+rsp*2]\n");
    TestModule module;
    Assem_x64 assembler(input, &module);
    try {
        assembler.assemble();
    } catch (const Ex &) {
        std::cout << "[PASS] rejects RSP as a SIB index\n";
        return true;
    }
    std::cerr << "[FAIL] accepted RSP as a SIB index\n";
    return false;
}

int main() {
    const bool first = testAssemblyAndRelocations();
    const bool second = testAbsoluteQwordSymbolRelocation();
    const bool third = testNumericRipDisplacement();
    const bool fourth = testRejectsRspAsIndex();
    if (!first || !second || !third || !fourth) return 1;
    std::cout << "All X64.15 assembler integration tests passed.\n";
    return 0;
}
