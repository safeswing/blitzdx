$ErrorActionPreference = 'Stop'

$root = (Get-Location).Path
$required = @(
    'linker\module_format.h',
    'linker\linker.h',
    'linker\linker_x64.inl',
    'compiler\codegen_x64\codegen_x64.cpp',
    'compiler\assem_x64\assem_x64.cpp',
    'bbruntime_dll\runtime_x64.inl'
)
foreach ($path in $required) {
    if (-not (Test-Path -LiteralPath (Join-Path $root $path) -PathType Leaf)) {
        throw "Required source file not found: $path. Run this script from the BlitzDX repository root."
    }
}
if (Test-Path -LiteralPath (Join-Path $root 'linker\x64_unwind.h')) {
    throw 'linker\x64_unwind.h already exists. Refusing to overwrite an existing file.'
}

$files = @{}
$lineEndings = @{}
foreach ($path in $required) {
    $raw = [System.IO.File]::ReadAllText((Join-Path $root $path))
    $lineEndings[$path] = if ($raw.Contains("`r`n")) { "`r`n" } else { "`n" }
    $files[$path] = $raw.Replace("`r`n", "`n")
}

function Replace-ExactlyOnce {
    param(
        [string]$Path,
        [string]$Old,
        [string]$New,
        [string]$Description
    )
    $source = $script:files[$Path]
    $first = $source.IndexOf($Old, [System.StringComparison]::Ordinal)
    if ($first -lt 0) { throw "Patch anchor not found ($Description) in $Path. No files have been changed." }
    $second = $source.IndexOf($Old, $first + $Old.Length, [System.StringComparison]::Ordinal)
    if ($second -ge 0) { throw "Patch anchor is not unique ($Description) in $Path. No files have been changed." }
    $script:files[$Path] = $source.Substring(0, $first) + $New + $source.Substring($first + $Old.Length)
}

# Module format: X64.16 adds a function-unwind record table after relocations.
Replace-ExactlyOnce 'linker\module_format.h' @'
static const std::uint32_t kX64ModuleVersion = 1;

enum class X64RelocationKind : std::uint32_t {
    Relative32 = 1,
    Absolute64 = 2
};
'@ @'
static const std::uint32_t kX64ModuleVersion = 2;

enum class X64RelocationKind : std::uint32_t {
    Relative32 = 1,
    Absolute64 = 2
};

struct X64FunctionUnwindRecord {
    std::uint32_t beginOffset;
    std::uint32_t endOffset;
    std::uint32_t frameBytes;
};
'@ 'module format version and unwind record'

# Module interface: only the x64 ABI receives this extension; Win32 vtables stay unchanged.
Replace-ExactlyOnce 'linker\linker.h' @'
    virtual bool addReloc64( const char *sym,int offset,std::int64_t addend ){
        (void)sym; (void)offset; (void)addend; return false;
    }
    virtual bool findSymbolAddress( const char *sym,std::uintptr_t *address ){
'@ @'
    virtual bool addReloc64( const char *sym,int offset,std::int64_t addend ){
        (void)sym; (void)offset; (void)addend; return false;
    }
#ifdef _WIN64
    virtual bool addFunctionUnwind(int beginOffset, int endOffset, int frameBytes) {
        (void)beginOffset; (void)endOffset; (void)frameBytes; return false;
    }
#endif
    virtual bool findSymbolAddress( const char *sym,std::uintptr_t *address ){
'@ 'Module x64 unwind interface'

# Code generator: bracket each generated function and report its exact fixed stack allocation.
Replace-ExactlyOnce 'compiler\codegen_x64\codegen_x64.cpp' @'
    frameBytes = (frameBytes + 15) & ~15;

    out << "\t.align 16\n";
    out << functionLabel << "\n";
'@ @'
    frameBytes = (frameBytes + 15) & ~15;
    if (frameBytes < 0 || (frameBytes & 15) != 0)
        throw Ex("x64 function stack frame size is invalid");

    out << "\t.align 16\n";
    out << "\t.x64_unwind_begin " << frameBytes << "\n";
    out << functionLabel << "\n";
'@ 'code generator unwind begin'
Replace-ExactlyOnce 'compiler\codegen_x64\codegen_x64.cpp' @'
    out << "\tmov rsp,rbp\n";
    out << "\tpop rbp\n";
    out << "\tret\n";

    codeFragments.clear();
'@ @'
    out << "\tmov rsp,rbp\n";
    out << "\tpop rbp\n";
    out << "\tret\n";
    out << "\t.x64_unwind_end\n";

    codeFragments.clear();
'@ 'code generator unwind end'

# Assembler: translate the two private directives into Module unwind records.
Replace-ExactlyOnce 'compiler\assem_x64\assem_x64.cpp' @'
    Encoder encoder;
    std::string line;
    while (std::getline(in, line)) {
'@ @'
    Encoder encoder;
    std::string line;
    bool unwindFunctionOpen = false;
    int unwindBeginOffset = 0;
    int unwindFrameBytes = 0;
    while (std::getline(in, line)) {
'@ 'assembler unwind state'
Replace-ExactlyOnce 'compiler\assem_x64\assem_x64.cpp' @'
            if (!name.empty() && name[0] == '.') {
                if (name == ".align") {
'@ @'
            if (!name.empty() && name[0] == '.') {
                if (name == ".x64_unwind_begin") {
                    std::int64_t frameBytes = 0;
                    if (unwindFunctionOpen || !parseInteger(operandText, &frameBytes) ||
                        frameBytes < 0 || frameBytes > INT32_MAX || (frameBytes & 15) != 0)
                        throw Ex("invalid or nested .x64_unwind_begin directive");
                    unwindBeginOffset = mod->getPC();
                    if (unwindBeginOffset < 0) throw Ex("x64 module code size exceeds the linker offset range");
                    unwindFrameBytes = static_cast<int>(frameBytes);
                    unwindFunctionOpen = true;
                } else if (name == ".x64_unwind_end") {
                    if (!operandText.empty() || !unwindFunctionOpen)
                        throw Ex(".x64_unwind_end has no matching .x64_unwind_begin");
                    const int endOffset = mod->getPC();
                    if (endOffset <= unwindBeginOffset ||
                        !mod->addFunctionUnwind(unwindBeginOffset, endOffset, unwindFrameBytes))
                        throw Ex("unable to record x64 function unwind metadata");
                    unwindFunctionOpen = false;
                } else if (name == ".align") {
'@ 'assembler unwind directives'
# Insert EOF validation at the end of Assem_x64::assemble.
$assemblerPath = 'compiler\assem_x64\assem_x64.cpp'
$assemblerSource = $files[$assemblerPath].TrimEnd([char[]]"`n`r")
$oldTail = @'
    }
}
'@.TrimEnd([char[]]"`n`r")
$newTail = @'
    }
    if (unwindFunctionOpen) throw Ex("x64 assembler reached EOF inside an unwind-described function");
}
'@.TrimEnd([char[]]"`n`r")
if (-not $assemblerSource.EndsWith($oldTail)) {
    throw 'Could not locate the end of Assem_x64::assemble for EOF validation. No files have been changed.'
}
$files[$assemblerPath] = $assemblerSource.Substring(0, $assemblerSource.Length - $oldTail.Length) + $newTail + "`n"

# Native x64 linker: hold records, serialize them, and register them for in-memory linked modules.
Replace-ExactlyOnce 'linker\linker_x64.inl' @'
// X64.15 native x64 module linker. Included by linker.cpp under _WIN64.
'@ @'
// X64.16 native x64 module linker with dynamically registered unwind metadata.
'@ 'linker milestone comment'
Replace-ExactlyOnce 'linker\linker_x64.inl' @'
#include "module_format.h"

#include <algorithm>
'@ @'
#include "module_format.h"
#include "x64_unwind.h"

#include <algorithm>
'@ 'include shared unwind builder'
Replace-ExactlyOnce 'linker\linker_x64.inl' @'
struct X64RelocationRecord {
    X64RelocationKind kind;
    std::uint32_t offset;
    std::string symbol;
    std::int64_t addend;
};
'@ @'
struct X64RelocationRecord {
    X64RelocationKind kind;
    std::uint32_t offset;
    std::string symbol;
    std::int64_t addend;
};

using blitzdx::linker::X64FunctionUnwindRecord;
'@ 'linker unwind record alias'
Replace-ExactlyOnce 'linker\linker_x64.inl' @'
    BBModule64() : code_(), symbols_(), relocations_(), executable_(0), linked_(false) {}

    virtual ~BBModule64() {
        if (executable_) VirtualFree(executable_, 0, MEM_RELEASE);
    }
'@ @'
    BBModule64() : code_(), symbols_(), relocations_(), functionUnwinds_(),
        executable_(0), linked_(false), unwindTable_(0), unwindRegistered_(false) {}

    virtual ~BBModule64() {
        if (unwindRegistered_ && unwindTable_ && !RtlDeleteFunctionTable(unwindTable_)) return;
        if (executable_) VirtualFree(executable_, 0, MEM_RELEASE);
    }
'@ 'linker module lifetime'
Replace-ExactlyOnce 'linker\linker_x64.inl' @'
        executable_ = VirtualAlloc(0, code_.size(), MEM_COMMIT | MEM_RESERVE,
                                   PAGE_EXECUTE_READWRITE);
        if (!executable_) return 0;
        std::memcpy(executable_, &code_[0], code_.size());
        linked_ = true;
'@ @'
        std::size_t allocationSize = 0;
        if (!blitzdx::linker::x64UnwindAllocationSize(
                code_.size(), functionUnwinds_.size(), &allocationSize)) return 0;
        executable_ = VirtualAlloc(0, allocationSize, MEM_COMMIT | MEM_RESERVE,
                                   PAGE_EXECUTE_READWRITE);
        if (!executable_) return 0;
        std::memcpy(executable_, &code_[0], code_.size());
        linked_ = true;
        if (!blitzdx::linker::x64BuildFunctionTable(executable_,
                static_cast<std::uint32_t>(code_.size()), functionUnwinds_, &unwindTable_)) {
            VirtualFree(executable_, 0, MEM_RELEASE);
            executable_ = 0; linked_ = false; unwindTable_ = 0;
            return 0;
        }
'@ 'in-memory linker allocation'
Replace-ExactlyOnce 'linker\linker_x64.inl' @'
        FlushInstructionCache(GetCurrentProcess(), executable_, code_.size());
        return executable_;
'@ @'
        if (unwindTable_) {
            if (!RtlAddFunctionTable(unwindTable_, static_cast<DWORD>(functionUnwinds_.size()),
                    static_cast<DWORD64>(reinterpret_cast<std::uintptr_t>(executable_)))) {
                VirtualFree(executable_, 0, MEM_RELEASE);
                executable_ = 0; linked_ = false; unwindTable_ = 0;
                return 0;
            }
            unwindRegistered_ = true;
        }
        FlushInstructionCache(GetCurrentProcess(), executable_, code_.size());
        return executable_;
'@ 'in-memory linker function table registration'
Replace-ExactlyOnce 'linker\linker_x64.inl' @'
        if (code_.size() > (std::numeric_limits<std::uint32_t>::max)() ||
            symbols_.size() > (std::numeric_limits<std::uint32_t>::max)() ||
            relocations_.size() > (std::numeric_limits<std::uint32_t>::max)()) return false;
'@ @'
        if (code_.size() > (std::numeric_limits<std::uint32_t>::max)() ||
            symbols_.size() > (std::numeric_limits<std::uint32_t>::max)() ||
            relocations_.size() > (std::numeric_limits<std::uint32_t>::max)() ||
            functionUnwinds_.empty() ||
            functionUnwinds_.size() > (std::numeric_limits<std::uint32_t>::max)()) return false;
'@ 'linker executable validation'
Replace-ExactlyOnce 'linker\linker_x64.inl' @'
        appendU32(payload, localSymbolCount);
        appendU32(payload, static_cast<std::uint32_t>(relocations_.size()));
        payload.insert(payload.end(), code_.begin(), code_.end());
'@ @'
        appendU32(payload, localSymbolCount);
        appendU32(payload, static_cast<std::uint32_t>(relocations_.size()));
        appendU32(payload, static_cast<std::uint32_t>(functionUnwinds_.size()));
        payload.insert(payload.end(), code_.begin(), code_.end());
'@ 'serialize unwind count'
Replace-ExactlyOnce 'linker\linker_x64.inl' @'
        for (std::size_t i = 0; i < relocations_.size(); ++i) {
            const X64RelocationRecord &relocation = relocations_[i];
            appendU32(payload, static_cast<std::uint32_t>(relocation.kind));
            appendU32(payload, relocation.offset);
            if (!appendString(payload, relocation.symbol)) return false;
            appendU64(payload, static_cast<std::uint64_t>(relocation.addend));
        }
        if (payload.size() > (std::numeric_limits<DWORD>::max)()) return false;
'@ @'
        for (std::size_t i = 0; i < relocations_.size(); ++i) {
            const X64RelocationRecord &relocation = relocations_[i];
            appendU32(payload, static_cast<std::uint32_t>(relocation.kind));
            appendU32(payload, relocation.offset);
            if (!appendString(payload, relocation.symbol)) return false;
            appendU64(payload, static_cast<std::uint64_t>(relocation.addend));
        }
        for (std::size_t i = 0; i < functionUnwinds_.size(); ++i) {
            appendU32(payload, functionUnwinds_[i].beginOffset);
            appendU32(payload, functionUnwinds_[i].endOffset);
            appendU32(payload, functionUnwinds_[i].frameBytes);
        }
        if (payload.size() > (std::numeric_limits<DWORD>::max)()) return false;
'@ 'serialize function unwind records'
Replace-ExactlyOnce 'linker\linker_x64.inl' @'
    virtual bool addReloc64(const char *symbol, int offset, std::int64_t addend) {
        if (!symbol || !*symbol || offset < 0) return false;
        X64RelocationRecord relocation;
        relocation.kind = X64RelocationKind::Absolute64;
        relocation.offset = static_cast<std::uint32_t>(offset);
        relocation.symbol = symbol;
        relocation.addend = addend;
        relocations_.push_back(relocation);
        return true;
    }
'@ @'
    virtual bool addReloc64(const char *symbol, int offset, std::int64_t addend) {
        if (!symbol || !*symbol || offset < 0) return false;
        X64RelocationRecord relocation;
        relocation.kind = X64RelocationKind::Absolute64;
        relocation.offset = static_cast<std::uint32_t>(offset);
        relocation.symbol = symbol;
        relocation.addend = addend;
        relocations_.push_back(relocation);
        return true;
    }

    virtual bool addFunctionUnwind(int beginOffset, int endOffset, int frameBytes) {
        if (beginOffset < 0 || endOffset <= beginOffset || frameBytes < 0 ||
            (frameBytes & 15) != 0 || static_cast<std::size_t>(endOffset) > code_.size()) return false;
        if (!functionUnwinds_.empty() &&
            static_cast<std::uint32_t>(beginOffset) < functionUnwinds_.back().endOffset) return false;
        X64FunctionUnwindRecord record;
        record.beginOffset = static_cast<std::uint32_t>(beginOffset);
        record.endOffset = static_cast<std::uint32_t>(endOffset);
        record.frameBytes = static_cast<std::uint32_t>(frameBytes);
        functionUnwinds_.push_back(record);
        return true;
    }
'@ 'linker stores unwind ranges'
Replace-ExactlyOnce 'linker\linker_x64.inl' @'
    std::vector<std::uint8_t> code_;
    std::map<std::string, X64SymbolRecord> symbols_;
    std::vector<X64RelocationRecord> relocations_;
    void *executable_;
    bool linked_;
'@ @'
    std::vector<std::uint8_t> code_;
    std::map<std::string, X64SymbolRecord> symbols_;
    std::vector<X64RelocationRecord> relocations_;
    std::vector<X64FunctionUnwindRecord> functionUnwinds_;
    void *executable_;
    bool linked_;
    PRUNTIME_FUNCTION unwindTable_;
    bool unwindRegistered_;
'@ 'linker unwind members'

# Runtime: read version 2 metadata, allocate code and tables together, register, then unregister before freeing.
Replace-ExactlyOnce 'bbruntime_dll\runtime_x64.inl' @'
// X64.15 versioned x64 module loader. Included by bbruntime_dll.cpp under _WIN64.
'@ @'
// X64.16 x64 module loader with dynamic Windows unwind-table registration.
'@ 'runtime milestone comment'
Replace-ExactlyOnce 'bbruntime_dll\runtime_x64.inl' @'
#include "../linker/module_format.h"
'@ @'
#include "../linker/module_format.h"
#include "../linker/x64_unwind.h"
'@ 'runtime shared unwind builder include'
Replace-ExactlyOnce 'bbruntime_dll\runtime_x64.inl' @'
static void *x64_module_pc = 0;
static std::map<std::string, std::uintptr_t> x64_module_symbols;
'@ @'
static void *x64_module_pc = 0;
static PRUNTIME_FUNCTION x64_function_table = 0;
static bool x64_function_table_registered = false;
static std::map<std::string, std::uintptr_t> x64_module_symbols;
'@ 'runtime unwind globals'
Replace-ExactlyOnce 'bbruntime_dll\runtime_x64.inl' @'
    if (!resource) x64RuntimeFail("The executable does not contain the X64.15 module resource.");
'@ @'
    if (!resource) x64RuntimeFail("The executable does not contain the X64.16 module resource.");
'@ 'runtime resource version message'
Replace-ExactlyOnce 'bbruntime_dll\runtime_x64.inl' @'
    std::uint32_t version = 0, codeSize = 0, symbolCount = 0, relocationCount = 0;
    if (!reader.readU32(&version) || !reader.readU32(&codeSize) ||
        !reader.readU32(&symbolCount) || !reader.readU32(&relocationCount) ||
        version != blitzdx::linker::kX64ModuleVersion || codeSize == 0 || codeSize > reader.remaining()) {
        x64RuntimeFail("Unsupported or truncated X64.15 module header.");
    }

    x64_module_pc = VirtualAlloc(0, codeSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!x64_module_pc) x64RuntimeFail("Unable to allocate executable memory for the x64 module.");
'@ @'
    std::uint32_t version = 0, codeSize = 0, symbolCount = 0, relocationCount = 0, functionUnwindCount = 0;
    if (!reader.readU32(&version) || !reader.readU32(&codeSize) ||
        !reader.readU32(&symbolCount) || !reader.readU32(&relocationCount) ||
        !reader.readU32(&functionUnwindCount) ||
        version != blitzdx::linker::kX64ModuleVersion || codeSize == 0 ||
        functionUnwindCount == 0 || functionUnwindCount > reader.remaining() / 12u ||
        codeSize > reader.remaining()) {
        x64RuntimeFail("Unsupported or truncated X64.16 module header.");
    }

    std::size_t moduleAllocationSize = 0;
    if (!blitzdx::linker::x64UnwindAllocationSize(codeSize, functionUnwindCount, &moduleAllocationSize))
        x64RuntimeFail("The x64 module unwind table exceeds the supported address range.");
    x64_module_pc = VirtualAlloc(0, moduleAllocationSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!x64_module_pc) x64RuntimeFail("Unable to allocate executable memory for the x64 module.");
'@ 'runtime v2 header and combined allocation'
Replace-ExactlyOnce 'bbruntime_dll\runtime_x64.inl' @'
    if (reader.remaining() != 0) x64RuntimeFail("Unexpected trailing data in the x64 module resource.");

    for (std::size_t i = 0; i < relocations.size(); ++i) {
'@ @'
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

    for (std::size_t i = 0; i < relocations.size(); ++i) {
'@ 'runtime parse function unwind records'
Replace-ExactlyOnce 'bbruntime_dll\runtime_x64.inl' @'
    FlushInstructionCache(GetCurrentProcess(), x64_module_pc, codeSize);
}

} // namespace
'@ @'
    if (!blitzdx::linker::x64BuildFunctionTable(x64_module_pc, codeSize,
            functionUnwinds, &x64_function_table) || !x64_function_table) {
        x64RuntimeFail("Unable to construct the x64 runtime function table.");
    }
    if (!RtlAddFunctionTable(x64_function_table, functionUnwindCount,
            static_cast<DWORD64>(reinterpret_cast<std::uintptr_t>(x64_module_pc)))) {
        x64_function_table = 0;
        x64RuntimeFail("Windows refused to register the x64 function-unwind table.");
    }
    x64_function_table_registered = true;
    FlushInstructionCache(GetCurrentProcess(), x64_module_pc, codeSize);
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
'@ 'runtime register and cleanup unwind table'
Replace-ExactlyOnce 'bbruntime_dll\runtime_x64.inl' @'
    x64_runtime->execute(reinterpret_cast<void (*)()>(x64_module_pc), parameters.c_str(), 0);
    x64_runtime->shutdown();
    _DllMainCRTStartup(instance, DLL_PROCESS_DETACH, 0);
'@ @'
    x64_runtime->execute(reinterpret_cast<void (*)()>(x64_module_pc), parameters.c_str(), 0);
    x64_runtime->shutdown();
    x64UnloadModule();
    _DllMainCRTStartup(instance, DLL_PROCESS_DETACH, 0);
'@ 'runtime unregister before module release'

# Shared helper header. It constructs version-1 Windows x64 unwind records for
# the exact prologue emitted by Codegen_x64::leave.
$newHeader = @'
#ifndef BLITZDX_X64_UNWIND_H
#define BLITZDX_X64_UNWIND_H

#include "module_format.h"

#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace blitzdx {
namespace linker {

static inline std::size_t x64AlignUp4(std::size_t value) {
    return (value + 3u) & ~static_cast<std::size_t>(3u);
}

static inline bool x64UnwindCodeSlots(std::uint32_t frameBytes, std::size_t *slots) {
    if (!slots || (frameBytes & 15u) != 0) return false;

    // Every generated function pushes RBP and establishes RBP = RSP.
    // A nonzero local frame is allocated by one SUB RSP, imm32 instruction.
    std::size_t count = 2; // UWOP_SET_FPREG and UWOP_PUSH_NONVOL.
    if (frameBytes != 0) {
        if (frameBytes <= 128u) count += 1;           // UWOP_ALLOC_SMALL.
        else if (frameBytes <= 0x7FFF8u) count += 2;  // UWOP_ALLOC_LARGE, OpInfo 0.
        else count += 3;                              // UWOP_ALLOC_LARGE, OpInfo 1.
    }
    if (count & 1u) ++count;
    *slots = count;
    return true;
}

static inline bool x64UnwindAllocationSize(std::size_t codeSize,
                                            std::size_t functionCount,
                                            std::size_t *allocationSize) {
    if (!allocationSize) return false;
    const std::size_t maximum = (std::numeric_limits<std::size_t>::max)();
    std::size_t offset = x64AlignUp4(codeSize);
    if (functionCount > (maximum - offset) / sizeof(RUNTIME_FUNCTION)) return false;
    offset += functionCount * sizeof(RUNTIME_FUNCTION);
    offset = x64AlignUp4(offset);
    // The largest supported UNWIND_INFO occupies 16 bytes.
    if (functionCount > (maximum - offset) / 16u) return false;
    offset += functionCount * 16u;
    if (offset > (std::numeric_limits<std::uint32_t>::max)()) return false;
    *allocationSize = offset;
    return true;
}

static inline void x64SetUnwindCode(PUNWIND_INFO info, std::size_t slot,
                                    UCHAR codeOffset, UCHAR operation, UCHAR operationInfo) {
    info->UnwindCode[slot].CodeOffset = codeOffset;
    info->UnwindCode[slot].UnwindOp = operation;
    info->UnwindCode[slot].OpInfo = operationInfo;
}

static inline bool x64BuildFunctionTable(
    void *allocationBase,
    std::uint32_t codeSize,
    const std::vector<X64FunctionUnwindRecord> &functions,
    PRUNTIME_FUNCTION *functionTable) {

    if (!allocationBase || !functionTable) return false;
    *functionTable = 0;
    if (functions.empty()) return true;

    std::size_t allocationSize = 0;
    if (!x64UnwindAllocationSize(codeSize, functions.size(), &allocationSize)) return false;

    const std::size_t tableOffset = x64AlignUp4(codeSize);
    const std::size_t tableBytes = functions.size() * sizeof(RUNTIME_FUNCTION);
    std::size_t unwindOffset = x64AlignUp4(tableOffset + tableBytes);
    if (unwindOffset > allocationSize) return false;

    PRUNTIME_FUNCTION table = reinterpret_cast<PRUNTIME_FUNCTION>(
        static_cast<std::uint8_t *>(allocationBase) + tableOffset);
    std::memset(table, 0, tableBytes);

    std::uint32_t previousEnd = 0;
    for (std::size_t i = 0; i < functions.size(); ++i) {
        const X64FunctionUnwindRecord &function = functions[i];
        if (function.beginOffset >= function.endOffset || function.endOffset > codeSize ||
            function.frameBytes > 0x7FFFFFFFu || (function.frameBytes & 15u) != 0 ||
            (i != 0 && function.beginOffset < previousEnd)) return false;

        std::size_t codeSlots = 0;
        if (!x64UnwindCodeSlots(function.frameBytes, &codeSlots)) return false;
        const std::size_t infoBytes = 4u + codeSlots * sizeof(UNWIND_CODE);
        if (unwindOffset > allocationSize || infoBytes > allocationSize - unwindOffset ||
            unwindOffset > (std::numeric_limits<std::uint32_t>::max)()) return false;

        PUNWIND_INFO info = reinterpret_cast<PUNWIND_INFO>(
            static_cast<std::uint8_t *>(allocationBase) + unwindOffset);
        std::memset(info, 0, infoBytes);
        info->Version = 1;
        info->Flags = 0;
        info->SizeOfProlog = function.frameBytes ? 11 : 4;
        info->FrameRegister = 5; // RBP.
        info->FrameOffset = 0;

        std::size_t slot = 0;
        if (function.frameBytes != 0) {
            if (function.frameBytes <= 128u) {
                x64SetUnwindCode(info, slot++, 11, UWOP_ALLOC_SMALL,
                    static_cast<UCHAR>(function.frameBytes / 8u - 1u));
            } else if (function.frameBytes <= 0x7FFF8u) {
                x64SetUnwindCode(info, slot++, 11, UWOP_ALLOC_LARGE, 0);
                info->UnwindCode[slot++].FrameOffset =
                    static_cast<USHORT>(function.frameBytes / 8u);
            } else {
                x64SetUnwindCode(info, slot++, 11, UWOP_ALLOC_LARGE, 1);
                info->UnwindCode[slot++].FrameOffset =
                    static_cast<USHORT>(function.frameBytes & 0xFFFFu);
                info->UnwindCode[slot++].FrameOffset =
                    static_cast<USHORT>(function.frameBytes >> 16);
            }
        }

        // The generated prologue is PUSH RBP (1 byte), MOV RBP,RSP (3 bytes),
        // then optional SUB RSP,imm32 (7 bytes). Codes are descending by offset.
        x64SetUnwindCode(info, slot++, 4, UWOP_SET_FPREG, 0);
        x64SetUnwindCode(info, slot++, 1, UWOP_PUSH_NONVOL, 5);
        info->CountOfCodes = static_cast<UCHAR>(slot);

        table[i].BeginAddress = function.beginOffset;
        table[i].EndAddress = function.endOffset;
        table[i].UnwindData = static_cast<DWORD>(unwindOffset);

        unwindOffset = x64AlignUp4(unwindOffset + infoBytes);
        previousEnd = function.endOffset;
    }

    *functionTable = table;
    return true;
}

} // namespace linker
} // namespace blitzdx

#endif
'@

# Validate that every expected source file was changed in memory before writing anything.
foreach ($path in $required) {
    if ($files[$path] -eq [System.IO.File]::ReadAllText((Join-Path $root $path))) {
        throw "No edit was applied to $path. Refusing to write a partial patch."
    }
}

$backupRoot = Join-Path $env:TEMP ("BlitzDX-X64.16-backup-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Path $backupRoot -Force | Out-Null
foreach ($path in $required) {
    $destination = Join-Path $backupRoot $path
    New-Item -ItemType Directory -Path (Split-Path -Parent $destination) -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $root $path) -Destination $destination
}

$encoding = New-Object -TypeName System.Text.UTF8Encoding -ArgumentList $false
foreach ($path in $required) {
    $output = $files[$path].Replace("`n", $lineEndings[$path])
    [System.IO.File]::WriteAllText((Join-Path $root $path), $output, $encoding)
}
[System.IO.File]::WriteAllText((Join-Path $root 'linker\x64_unwind.h'), $newHeader, $encoding)

Write-Host 'X64.16 dynamic unwind integration applied.' -ForegroundColor Green
Write-Host "Backup of original files: $backupRoot"
Write-Host 'Modified: linker\module_format.h, linker\linker.h, linker\linker_x64.inl'
Write-Host 'Modified: compiler\codegen_x64\codegen_x64.cpp, compiler\assem_x64\assem_x64.cpp'
Write-Host 'Modified: bbruntime_dll\runtime_x64.inl'
Write-Host 'Added:    linker\x64_unwind.h'
