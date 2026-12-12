[CmdletBinding()]
param(
    [string]$RepoRoot = (Get-Location).Path
)

$ErrorActionPreference = 'Stop'
$root = [System.IO.Path]::GetFullPath($RepoRoot)
$target = Join-Path $root 'linker\x64_unwind.h'

$requiredFiles = @(
    (Join-Path $root 'linker\linker.cpp'),
    (Join-Path $root 'bbruntime_dll\runtime_x64.inl')
)
foreach ($file in $requiredFiles) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) {
        throw "RepoRoot does not look like the BlitzDX source root: $root"
    }
}
if (-not (Test-Path -LiteralPath $target -PathType Leaf)) {
    throw "Target linker\x64_unwind.h was not found under: $root"
}

$current = [System.IO.File]::ReadAllText($target)
$hasProjectGuard = $current -match '(?m)^\s*#ifndef\s+BLITZDX_X64_UNWIND_H\b'
$hasLinkerNamespace = $current -match 'namespace\s+linker\s*\{'
$hasFunctionRangeBuilder = $current -match 'x64BuildFunctionTable'
$hasRuntimeFunctionLayout = $current -match '\bRUNTIME_FUNCTION\b'
if (-not ($hasProjectGuard -and $hasLinkerNamespace -and $hasFunctionRangeBuilder -and $hasRuntimeFunctionLayout)) {
    throw 'The target is not a recognizable BlitzDX X64.16 unwind header. No files changed.'
}

# Self-contained replacement. This deliberately uses private BlitzDX type and
# operation names rather than SDK UNWIND_INFO/UNWIND_CODE/UWOP_* declarations.
$newText = @'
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

enum X64NativeUnwindOperation {
    X64_UWOP_PUSH_NONVOL = 0,
    X64_UWOP_ALLOC_LARGE = 1,
    X64_UWOP_ALLOC_SMALL = 2,
    X64_UWOP_SET_FPREG = 3
};

struct X64NativeUnwindCode {
    union {
        struct {
            UCHAR CodeOffset;
            UCHAR UnwindOp : 4;
            UCHAR OpInfo : 4;
        } Code;
        USHORT FrameOffset;
    };
};

struct X64NativeUnwindInfo {
    UCHAR Version : 3;
    UCHAR Flags : 5;
    UCHAR SizeOfProlog;
    UCHAR CountOfCodes;
    UCHAR FrameRegister : 4;
    UCHAR FrameOffset : 4;
    X64NativeUnwindCode UnwindCode[1];
};

static_assert(sizeof(X64NativeUnwindCode) == 2,
              "Windows x64 unwind-code slot must be exactly two bytes");
static_assert(offsetof(X64NativeUnwindInfo, UnwindCode) == 4,
              "Windows x64 unwind-info header must be exactly four bytes");
static_assert(sizeof(RUNTIME_FUNCTION) == 12,
              "Windows x64 RUNTIME_FUNCTION must be exactly twelve bytes");

static inline std::size_t x64AlignUp4(std::size_t value) {
    return (value + 3u) & ~static_cast<std::size_t>(3u);
}

static inline bool x64UnwindCodeSlots(std::uint32_t frameBytes, std::size_t *slots) {
    if (!slots || (frameBytes & 15u) != 0) return false;

    // Every generated function pushes RBP and establishes RBP = RSP.
    // A nonzero local frame is allocated by one SUB RSP, imm32 instruction.
    std::size_t count = 2; // SET_FPREG and PUSH_NONVOL.
    if (frameBytes != 0) {
        if (frameBytes <= 128u) count += 1;           // ALLOC_SMALL.
        else if (frameBytes <= 0x7FFF8u) count += 2;  // ALLOC_LARGE, OpInfo 0.
        else count += 3;                              // ALLOC_LARGE, OpInfo 1.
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
    // Six unwind-code slots plus the four-byte header occupy sixteen bytes.
    if (functionCount > (maximum - offset) / 16u) return false;
    offset += functionCount * 16u;
    if (offset > (std::numeric_limits<std::uint32_t>::max)()) return false;
    *allocationSize = offset;
    return true;
}

static inline void x64SetUnwindCode(X64NativeUnwindInfo *info, std::size_t slot,
                                    UCHAR codeOffset, UCHAR operation, UCHAR operationInfo) {
    info->UnwindCode[slot].Code.CodeOffset = codeOffset;
    info->UnwindCode[slot].Code.UnwindOp = operation;
    info->UnwindCode[slot].Code.OpInfo = operationInfo;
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
        const std::size_t infoBytes = 4u + codeSlots * sizeof(X64NativeUnwindCode);
        if (unwindOffset > allocationSize || infoBytes > allocationSize - unwindOffset ||
            unwindOffset > (std::numeric_limits<std::uint32_t>::max)()) return false;

        X64NativeUnwindInfo *info = reinterpret_cast<X64NativeUnwindInfo *>(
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
                x64SetUnwindCode(info, slot++, 11, X64_UWOP_ALLOC_SMALL,
                    static_cast<UCHAR>(function.frameBytes / 8u - 1u));
            } else if (function.frameBytes <= 0x7FFF8u) {
                x64SetUnwindCode(info, slot++, 11, X64_UWOP_ALLOC_LARGE, 0);
                info->UnwindCode[slot++].FrameOffset =
                    static_cast<USHORT>(function.frameBytes / 8u);
            } else {
                x64SetUnwindCode(info, slot++, 11, X64_UWOP_ALLOC_LARGE, 1);
                info->UnwindCode[slot++].FrameOffset =
                    static_cast<USHORT>(function.frameBytes & 0xFFFFu);
                info->UnwindCode[slot++].FrameOffset =
                    static_cast<USHORT>(function.frameBytes >> 16);
            }
        }

        // PUSH RBP is one byte, MOV RBP,RSP ends at byte four, and the
        // assembler emits SUB RSP,imm32 as seven bytes when the frame is nonzero.
        // Unwind operations are stored in descending prologue-offset order.
        x64SetUnwindCode(info, slot++, 4, X64_UWOP_SET_FPREG, 0);
        x64SetUnwindCode(info, slot++, 1, X64_UWOP_PUSH_NONVOL, 5);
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

# Remove comments before checking forbidden SDK-only names; documentation text
# can mention these names without creating a compile-time dependency.
$codeOnly = [regex]::Replace($newText, '(?s)/\*.*?\*/|//[^\r\n]*', '')
if ($codeOnly -notmatch '\bX64NativeUnwindInfo\b' -or
    $codeOnly -notmatch '\bX64NativeUnwindCode\b' -or
    $codeOnly -notmatch '\bRUNTIME_FUNCTION\b' -or
    $codeOnly -match '\bPUNWIND_INFO\b|\bUNWIND_CODE\b|\bUWOP_(PUSH_NONVOL|ALLOC_LARGE|ALLOC_SMALL|SET_FPREG)\b') {
    throw 'The embedded replacement failed its structural validation. No files changed.'
}

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$backupRoot = Join-Path $env:TEMP "BlitzDX-X64.16.2-backup-$stamp"
New-Item -ItemType Directory -Path $backupRoot -Force | Out-Null
$backup = Join-Path $backupRoot 'x64_unwind.h'
Copy-Item -LiteralPath $target -Destination $backup

try {
    if ($current.Contains("`r`n")) { $newText = $newText.Replace("`n", "`r`n") }
    $encoding = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($target, $newText, $encoding)

    $written = [System.IO.File]::ReadAllText($target)
    if ($written -notmatch '\bX64NativeUnwindInfo\b' -or
        $written -match '\bPUNWIND_INFO\b|\bUNWIND_CODE\b|\bUWOP_(PUSH_NONVOL|ALLOC_LARGE|ALLOC_SMALL|SET_FPREG)\b') {
        throw 'Post-write verification failed.'
    }
}
catch {
    Copy-Item -LiteralPath $backup -Destination $target -Force
    throw "Apply failed; original header restored from $backup. Details: $($_.Exception.Message)"
}

Write-Host 'X64.16.2 SDK type compatibility fix applied.' -ForegroundColor Green
Write-Host "Updated: $target"
Write-Host "Backup:  $backup"
Write-Host 'Only linker\x64_unwind.h was replaced.'
