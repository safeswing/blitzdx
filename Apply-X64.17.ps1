[CmdletBinding()]
param(
    [string]$RepoRoot = $PSScriptRoot
)

$ErrorActionPreference = 'Stop'
$root = [System.IO.Path]::GetFullPath($RepoRoot)
$relativePath = 'compiler\codegen_x64\tests\codegen_x64_tests.cpp'
$target = Join-Path $root $relativePath

if (-not (Test-Path -LiteralPath $target -PathType Leaf)) {
    throw "BlitzDX test source not found: $target. Pass -RepoRoot pointing to the repository root. No files changed."
}

$original = [System.IO.File]::ReadAllText($target)
$useCrLf = $original.Contains("`r`n")
$updated = $original.Replace("`r`n", "`n")

if ($updated.Contains('testNestedGosubUsesAlignedContinuationSlots') -or
    $updated.Contains('FunctionUnwindRecord')) {
    throw 'X64.17 changes appear to be already applied. No files changed.'
}

function Replace-ExactlyOnce {
    param(
        [string]$Source,
        [string]$Old,
        [string]$New,
        [string]$Description
    )

    $first = $Source.IndexOf($Old, [System.StringComparison]::Ordinal)
    if ($first -lt 0) {
        throw "Could not find the expected $Description anchor. No files changed."
    }
    $second = $Source.IndexOf($Old, $first + $Old.Length, [System.StringComparison]::Ordinal)
    if ($second -ge 0) {
        throw "The $Description anchor is not unique. No files changed."
    }

    return $Source.Substring(0, $first) + $New + $Source.Substring($first + $Old.Length)
}

$platformGuard = @'
#ifndef _WIN64
#error X64.17 code-generator tests must be compiled for Windows x64.
#endif

'@
$updated = Replace-ExactlyOnce $updated '#include <cstdint>' ($platformGuard + '#include <cstdint>') 'x64 test platform guard'

$oldFields = '    std::vector<Relocation> relocations;'
$newFields = @'
    std::vector<Relocation> relocations;
    struct FunctionUnwindRecord { int beginOffset; int endOffset; int frameBytes; };
    std::vector<FunctionUnwindRecord> functionUnwinds;
'@
$updated = Replace-ExactlyOnce $updated $oldFields $newFields 'test-module unwind storage'

$oldMethod = '    bool findSymbol(const char *, int *) { return false; }'
$newMethod = @'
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
'@
$updated = Replace-ExactlyOnce $updated $oldMethod $newMethod 'test-module unwind callback'

$oldHelperAnchor = 'static bool testIntegerLocalsAndArithmetic() {'
$newHelper = @'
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

static bool testIntegerLocalsAndArithmetic() {
'@
$updated = Replace-ExactlyOnce $updated $oldHelperAnchor $newHelper 'code-generator helper insertion'

$oldTestAnchor = 'static bool testVoidFunctionReturnJumpsToEpilogue() {'
$newTest = @'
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
'@
$updated = Replace-ExactlyOnce $updated $oldTestAnchor $newTest 'nested GOSUB regression test insertion'

$oldMainCall = '    const bool n = testDebugCompilationIsRejected();'
$newMainCall = @'
    const bool n = testDebugCompilationIsRejected();
    const bool o = testNestedGosubUsesAlignedContinuationSlots();
'@
$updated = Replace-ExactlyOnce $updated $oldMainCall $newMainCall 'main test registration'

$oldCondition = '    if (!(a && b && c && d && e && f && g && h && i && j && k && l && m && n)) return 1;'
$newCondition = '    if (!(a && b && c && d && e && f && g && h && i && j && k && l && m && n && o)) return 1;'
$updated = Replace-ExactlyOnce $updated $oldCondition $newCondition 'main test result aggregation'

$oldSummary = '    std::cout << "All X64.15 code generator tests passed.\n";'
$newSummary = '    std::cout << "All X64.17 code generator regression tests passed.\n";'
$updated = Replace-ExactlyOnce $updated $oldSummary $newSummary 'test summary label'

if ($updated -notmatch 'addFunctionUnwind\(int beginOffset, int endOffset, int frameBytes\)' -or
    $updated -notmatch 'testNestedGosubUsesAlignedContinuationSlots' -or
    $updated -notmatch 'All X64\.17 code generator regression tests passed') {
    throw 'X64.17 test source validation failed. No files changed.'
}

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$backupRoot = Join-Path $env:TEMP "BlitzDX-X64.17-backup-$stamp"
New-Item -ItemType Directory -Path $backupRoot -Force | Out-Null
$backup = Join-Path $backupRoot 'codegen_x64_tests.cpp'
Copy-Item -LiteralPath $target -Destination $backup

try {
    if ($useCrLf) { $updated = $updated.Replace("`n", "`r`n") }
    $encoding = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($target, $updated, $encoding)

    $written = [System.IO.File]::ReadAllText($target)
    if ($written -notmatch 'testNestedGosubUsesAlignedContinuationSlots' -or
        $written -notmatch 'addFunctionUnwind\(int beginOffset, int endOffset, int frameBytes\)') {
        throw 'Post-write verification failed.'
    }
}
catch {
    Copy-Item -LiteralPath $backup -Destination $target -Force
    throw "Apply failed; original test source restored from $backup. Details: $($_.Exception.Message)"
}

Write-Host 'BlitzDX X64.17 regression tests applied.' -ForegroundColor Green
Write-Host "Updated: $target"
Write-Host "Backup:  $backup"
Write-Host 'Only compiler\codegen_x64\tests\codegen_x64_tests.cpp was modified.'
