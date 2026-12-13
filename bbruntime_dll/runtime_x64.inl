// X64.16 x64 module loader with dynamic Windows unwind-table registration.

#include "../linker/module_format.h"
#include "../linker/x64_unwind.h"

#include <cctype>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace {

static void *x64_module_pc = 0;
static PRUNTIME_FUNCTION x64_function_table = 0;
static bool x64_function_table_registered = false;
static std::map<std::string, std::uintptr_t> x64_module_symbols;
static std::map<std::string, std::uintptr_t> x64_runtime_symbols;
static Runtime *x64_runtime = 0;
static const std::size_t kX64FarBranchStubSize = 13;

static void x64WriteFarBranchStub(void *destination, std::uintptr_t target) {
    std::uint8_t *bytes = static_cast<std::uint8_t *>(destination);
    bytes[0] = 0x49; // mov r11, imm64
    bytes[1] = 0xBB;
    std::memcpy(bytes + 2, &target, sizeof(target));
    bytes[10] = 0x41; // jmp r11
    bytes[11] = 0xFF;
    bytes[12] = 0xE3;
}

static void x64RuntimeFail(const char *message) {
    MessageBoxA(0, message, "BlitzDX x64 runtime linker", MB_OK | MB_ICONERROR | MB_TOPMOST);
    ExitProcess(static_cast<UINT>(-1));
}

class X64PayloadReader {
public:
    X64PayloadReader(const void *data, std::size_t size)
        : current_(static_cast<const std::uint8_t *>(data)), remaining_(size) {}

    bool readU32(std::uint32_t *value) {
        if (!value || remaining_ < sizeof(std::uint32_t)) return false;
        *value = static_cast<std::uint32_t>(current_[0]) |
                 (static_cast<std::uint32_t>(current_[1]) << 8) |
                 (static_cast<std::uint32_t>(current_[2]) << 16) |
                 (static_cast<std::uint32_t>(current_[3]) << 24);
        current_ += sizeof(std::uint32_t);
        remaining_ -= sizeof(std::uint32_t);
        return true;
    }

    bool readU64(std::uint64_t *value) {
        std::uint32_t low = 0, high = 0;
        if (!value || !readU32(&low) || !readU32(&high)) return false;
        *value = static_cast<std::uint64_t>(low) | (static_cast<std::uint64_t>(high) << 32);
        return true;
    }

    bool readBytes(void *destination, std::size_t count) {
        if (count > remaining_ || (count && !destination)) return false;
        if (count) std::memcpy(destination, current_, count);
        current_ += count;
        remaining_ -= count;
        return true;
    }

    bool readString(std::string *value) {
        std::uint32_t length = 0;
        if (!value || !readU32(&length) || length > remaining_) return false;
        value->assign(reinterpret_cast<const char *>(current_), length);
        current_ += length;
        remaining_ -= length;
        return true;
    }

    std::size_t remaining() const { return remaining_; }

private:
    const std::uint8_t *current_;
    std::size_t remaining_;
};

struct X64LoadedRelocation {
    blitzdx::linker::X64RelocationKind kind;
    std::uint32_t offset;
    std::string symbol;
    std::int64_t addend;
};

static std::uintptr_t x64FindSymbol(const std::string &name) {
    std::map<std::string, std::uintptr_t>::const_iterator moduleIt = x64_module_symbols.find(name);
    if (moduleIt != x64_module_symbols.end()) return moduleIt->second;
    std::map<std::string, std::uintptr_t>::const_iterator runtimeIt = x64_runtime_symbols.find(name);
    if (runtimeIt != x64_runtime_symbols.end()) return runtimeIt->second;
    x64RuntimeFail((std::string("Unresolved x64 symbol: ") + name).c_str());
    return 0;
}

static std::string x64Lowercase(std::string value) {
    for (std::size_t i = 0; i < value.size(); ++i)
        value[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(value[i])));
    return value;
}

static void x64BuildRuntimeSymbols() {
    x64_runtime_symbols.clear();
    while (const char *rawName = x64_runtime->nextSym()) {
        std::string name(rawName);
        const std::uintptr_t address = x64_runtime->symValue(rawName);

        if (!name.empty() && name[0] == '_') {
            x64_runtime_symbols["_" + name] = address;
            continue;
        }

        if (!name.empty() && name[0] == '!') name = name.substr(1);
        if (!name.empty() && !std::isalnum(static_cast<unsigned char>(name[0])))
            name = name.substr(1);
        std::size_t end = 0;
        while (end < name.size() &&
               (std::isalnum(static_cast<unsigned char>(name[end])) || name[end] == '_')) ++end;
        name.resize(end);
        if (!name.empty()) x64_runtime_symbols["_f" + x64Lowercase(name)] = address;
    }
}

static void x64LoadAndRelocateModule() {
    HMODULE image = GetModuleHandleA(0);
    HRSRC resource = FindResourceExA(image, RT_RCDATA, MAKEINTRESOURCEA(1111),
        MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US));
    if (!resource) x64RuntimeFail("The executable does not contain the X64.16 module resource.");

    const DWORD resourceSize = SizeofResource(image, resource);
    if (!resourceSize) x64RuntimeFail("The x64 module resource is empty.");
    HGLOBAL loaded = LoadResource(image, resource);
    if (!loaded) x64RuntimeFail("Unable to load the x64 module resource.");
    const void *payload = LockResource(loaded);
    if (!payload) x64RuntimeFail("Unable to access the x64 module resource.");

    X64PayloadReader reader(payload, resourceSize);
    std::uint8_t magic[8] = {};
    if (!reader.readBytes(magic, sizeof(magic)) ||
        std::memcmp(magic, blitzdx::linker::kX64ModuleMagic, sizeof(magic)) != 0) {
        x64RuntimeFail("Unsupported or invalid x64 module resource signature.");
    }

    std::uint32_t version = 0, codeSize = 0, symbolCount = 0, relocationCount = 0, functionUnwindCount = 0;
    if (!reader.readU32(&version) || !reader.readU32(&codeSize) ||
        !reader.readU32(&symbolCount) || !reader.readU32(&relocationCount) ||
        !reader.readU32(&functionUnwindCount) ||
        version != blitzdx::linker::kX64ModuleVersion || codeSize == 0 ||
        functionUnwindCount == 0 || functionUnwindCount > reader.remaining() / 12u ||
        codeSize > reader.remaining()) {
        x64RuntimeFail("Unsupported or truncated X64.16 module header.");
    }

    if (relocationCount >
        ((std::numeric_limits<std::uint32_t>::max)() - codeSize) / kX64FarBranchStubSize)
        x64RuntimeFail("The x64 module is too large to link.");
    const std::uint32_t maxLinkedCodeSize = codeSize + relocationCount *
        static_cast<std::uint32_t>(kX64FarBranchStubSize);
    std::size_t moduleAllocationSize = 0;
    if (!blitzdx::linker::x64UnwindAllocationSize(maxLinkedCodeSize, functionUnwindCount, &moduleAllocationSize))
        x64RuntimeFail("The x64 module unwind table exceeds the supported address range.");
    x64_module_pc = VirtualAlloc(0, moduleAllocationSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!x64_module_pc) x64RuntimeFail("Unable to allocate executable memory for the x64 module.");
    if (!reader.readBytes(x64_module_pc, codeSize))
        x64RuntimeFail("The x64 module code section is truncated.");

    x64_module_symbols.clear();
    const std::uintptr_t moduleBase = reinterpret_cast<std::uintptr_t>(x64_module_pc);
    for (std::uint32_t i = 0; i < symbolCount; ++i) {
        std::uint32_t offset = 0;
        std::string name;
        if (!reader.readU32(&offset) || !reader.readString(&name) ||
            name.empty() || offset > codeSize ||
            x64_module_symbols.find(name) != x64_module_symbols.end()) {
            x64RuntimeFail("Invalid x64 module symbol table.");
        }
        x64_module_symbols[name] = moduleBase + offset;
    }

    std::vector<X64LoadedRelocation> relocations;
    relocations.reserve(relocationCount);
    for (std::uint32_t i = 0; i < relocationCount; ++i) {
        std::uint32_t kind = 0, offset = 0;
        std::uint64_t addendBits = 0;
        std::string symbol;
        if (!reader.readU32(&kind) || !reader.readU32(&offset) ||
            !reader.readString(&symbol) || !reader.readU64(&addendBits) || symbol.empty()) {
            x64RuntimeFail("Invalid x64 relocation table.");
        }
        X64LoadedRelocation relocation;
        relocation.kind = static_cast<blitzdx::linker::X64RelocationKind>(kind);
        relocation.offset = offset;
        relocation.symbol = symbol;
        std::memcpy(&relocation.addend, &addendBits, sizeof(relocation.addend));
        if ((relocation.kind == blitzdx::linker::X64RelocationKind::Relative32 &&
             (offset > codeSize || codeSize - offset < sizeof(std::int32_t))) ||
            (relocation.kind == blitzdx::linker::X64RelocationKind::Absolute64 &&
             (offset > codeSize || codeSize - offset < sizeof(std::uint64_t))) ||
            (relocation.kind != blitzdx::linker::X64RelocationKind::Relative32 &&
             relocation.kind != blitzdx::linker::X64RelocationKind::Absolute64)) {
            x64RuntimeFail("An x64 relocation points outside the generated code section.");
        }
        relocations.push_back(relocation);
    }
    if (functionUnwindCount > reader.remaining() / 12u)
        x64RuntimeFail("The x64 function-unwind count exceeds the remaining module payload.");
    std::vector<blitzdx::linker::X64FunctionUnwindRecord> functionUnwinds;
    functionUnwinds.reserve(functionUnwindCount);
    for (std::uint32_t i = 0; i < functionUnwindCount; ++i) {
        blitzdx::linker::X64FunctionUnwindRecord function;
        if (!reader.readU32(&function.beginOffset) || !reader.readU32(&function.endOffset) ||
            !reader.readU32(&function.frameBytes)) {
            x64RuntimeFail("The x64 function-unwind table is truncated.");
        }
        functionUnwinds.push_back(function);
    }
    if (reader.remaining() != 0) x64RuntimeFail("Unexpected trailing data in the x64 module resource.");

    std::size_t trampolineBytesUsed = 0;
    for (std::size_t i = 0; i < relocations.size(); ++i) {
        const X64LoadedRelocation &relocation = relocations[i];
        const std::uintptr_t target = x64FindSymbol(relocation.symbol);
        const std::uintptr_t patchAddress = moduleBase + relocation.offset;
        if (relocation.kind == blitzdx::linker::X64RelocationKind::Relative32) {
            std::int32_t current = 0;
            std::memcpy(&current, reinterpret_cast<const void *>(patchAddress), sizeof(current));
            const std::int64_t patched = static_cast<std::int64_t>(current) +
                static_cast<std::int64_t>(target) - static_cast<std::int64_t>(patchAddress);
            std::int64_t finalDisplacement = patched;
            if (patched < (std::numeric_limits<std::int32_t>::min)() ||
                patched > (std::numeric_limits<std::int32_t>::max)()) {
                const std::size_t trampolineOffset = static_cast<std::size_t>(codeSize) + trampolineBytesUsed;
                const std::uintptr_t trampolineAddress = moduleBase + trampolineOffset;
                const std::int64_t trampolineDisplacement = static_cast<std::int64_t>(current) +
                    static_cast<std::int64_t>(trampolineAddress) - static_cast<std::int64_t>(patchAddress);
                if (trampolineBytesUsed > static_cast<std::size_t>(maxLinkedCodeSize - codeSize) - kX64FarBranchStubSize ||
                    trampolineDisplacement < (std::numeric_limits<std::int32_t>::min)() ||
                    trampolineDisplacement > (std::numeric_limits<std::int32_t>::max)()) {
                    x64RuntimeFail("Unable to place an x64 far-branch stub.");
                }
                x64WriteFarBranchStub(reinterpret_cast<void *>(trampolineAddress), target);
                trampolineBytesUsed += kX64FarBranchStubSize;
                finalDisplacement = trampolineDisplacement;
            }
            const std::int32_t value = static_cast<std::int32_t>(finalDisplacement);
            std::memcpy(reinterpret_cast<void *>(patchAddress), &value, sizeof(value));
        } else {
            std::uint64_t current = 0;
            std::memcpy(&current, reinterpret_cast<const void *>(patchAddress), sizeof(current));
            const std::uint64_t value = current + static_cast<std::uint64_t>(target) +
                static_cast<std::uint64_t>(relocation.addend);
            std::memcpy(reinterpret_cast<void *>(patchAddress), &value, sizeof(value));
        }
    }
    if (!blitzdx::linker::x64BuildFunctionTable(x64_module_pc, maxLinkedCodeSize,
            functionUnwinds, &x64_function_table) || !x64_function_table) {
        x64RuntimeFail("Unable to construct the x64 runtime function table.");
    }
    if (!RtlAddFunctionTable(x64_function_table, functionUnwindCount,
            static_cast<DWORD64>(reinterpret_cast<std::uintptr_t>(x64_module_pc)))) {
        x64_function_table = 0;
        x64RuntimeFail("Windows refused to register the x64 function-unwind table.");
    }
    x64_function_table_registered = true;
    FlushInstructionCache(GetCurrentProcess(), x64_module_pc, codeSize + trampolineBytesUsed);
}

static void x64UnloadModule() {
    if (x64_function_table_registered && x64_function_table) {
        if (!RtlDeleteFunctionTable(x64_function_table))
            x64RuntimeFail("Windows could not unregister the x64 function-unwind table.");
        x64_function_table_registered = false;
        x64_function_table = 0;
    }
    if (x64_module_pc) {
        VirtualFree(x64_module_pc, 0, MEM_RELEASE);
        x64_module_pc = 0;
    }
    x64_module_symbols.clear();
    x64_runtime_symbols.clear();
}

} // namespace

extern "C" _declspec(dllexport) int _stdcall bbWinMain();
extern "C" BOOL WINAPI _DllMainCRTStartup(HANDLE, DWORD, LPVOID);

BOOL WINAPI DllMain(HANDLE, DWORD, LPVOID) {
    return TRUE;
}

int __stdcall bbWinMain() {
    HINSTANCE instance = GetModuleHandleA(0);
    _DllMainCRTStartup(instance, DLL_PROCESS_ATTACH, 0);

    x64_runtime = runtimeGetRuntime();
    x64_runtime->startup(instance);
    x64BuildRuntimeSymbols();
    x64LoadAndRelocateModule();

    std::string commandLine = GetCommandLineA();
    std::string parameters;
    while (!commandLine.empty() && commandLine[0] == ' ')
        commandLine.erase(commandLine.begin());
    if (!commandLine.empty() && commandLine[0] == '"') {
        const std::size_t end = commandLine.find('"', 1);
        if (end != std::string::npos) parameters = commandLine.substr(end + 1);
    } else {
        const std::size_t end = commandLine.find(' ');
        if (end != std::string::npos) parameters = commandLine.substr(end + 1);
    }

    x64_runtime->execute(reinterpret_cast<void (*)()>(x64_module_pc), parameters.c_str(), 0);
    x64_runtime->shutdown();
    x64UnloadModule();
    _DllMainCRTStartup(instance, DLL_PROCESS_DETACH, 0);
    ExitProcess(0);
    return 0;
}
