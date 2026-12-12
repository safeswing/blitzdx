[CmdletBinding()]
param(
    [string]$RepoRoot = (Get-Location).Path
)

$ErrorActionPreference = 'Stop'
$root = [System.IO.Path]::GetFullPath($RepoRoot)
$relativePath = 'compiler\codegen_x64\codegen_x64.cpp'
$target = Join-Path $root $relativePath

if (-not (Test-Path -LiteralPath $target -PathType Leaf)) {
    throw "BlitzDX source file not found: $target. Pass -RepoRoot pointing to the repository root. No files changed."
}

$original = [System.IO.File]::ReadAllText($target)
$useCrLf = $original.Contains("`r`n")
$normalized = $original.Replace("`r`n", "`n")

$old = @'
    case IR_JSR:
        emit(std::string("\tcall ") + node->sconst + "\n");
        return;
    case IR_RET:
        emit("\tret\n");
        return;
'@

$new = @'
    case IR_JSR: {
        // Blitz JSR/GOSUB labels are internal code regions, not ABI functions.
        // Keep RSP 16-byte aligned while recording the continuation in a
        // 16-byte stack slot. The target returns through the matching IR_RET.
        const std::string returnLabel = makeLabel("jsr_return");
        emit("\tsub rsp,16\n");
        emit(std::string("\tlea rax,[rip+") + returnLabel + "]\n");
        emit("\tmov qword [rsp+8],rax\n");
        emit(std::string("\tjmp ") + node->sconst + "\n");
        emitLabel(returnLabel);
        return;
    }
    case IR_RET:
        emit("\tmov r11,qword [rsp+8]\n");
        emit("\tadd rsp,16\n");
        emit("\tjmp r11\n");
        return;
'@

$first = $normalized.IndexOf($old, [System.StringComparison]::Ordinal)
if ($first -lt 0) {
    throw "Expected original IR_JSR/IR_RET code was not found in $relativePath. No files changed."
}
$second = $normalized.IndexOf($old, $first + $old.Length, [System.StringComparison]::Ordinal)
if ($second -ge 0) {
    throw "IR_JSR/IR_RET patch anchor is not unique in $relativePath. No files changed."
}

$updated = $normalized.Substring(0, $first) + $new + $normalized.Substring($first + $old.Length)
if ($updated -notmatch 'const std::string returnLabel = makeLabel\("jsr_return"\);' -or
    $updated -notmatch 'mov r11,qword \[rsp\+8\]' -or
    $updated -match 'case IR_JSR:\s*\r?\n\s*emit\(std::string\("\\tcall "\)') {
    throw "The generated X64.16.3 source failed validation. No files changed."
}

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$backupRoot = Join-Path $env:TEMP "BlitzDX-X64.16.3-backup-$stamp"
New-Item -ItemType Directory -Path $backupRoot -Force | Out-Null
$backup = Join-Path $backupRoot 'codegen_x64.cpp'
Copy-Item -LiteralPath $target -Destination $backup

try {
    if ($useCrLf) { $updated = $updated.Replace("`n", "`r`n") }
    $encoding = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($target, $updated, $encoding)

    $written = [System.IO.File]::ReadAllText($target)
    if ($written -notmatch 'const std::string returnLabel = makeLabel\("jsr_return"\);' -or
        $written -notmatch 'mov r11,qword \[rsp\+8\]' -or
        $written -notmatch 'add rsp,16') {
        throw 'Post-write verification failed.'
    }
}
catch {
    Copy-Item -LiteralPath $backup -Destination $target -Force
    throw "Apply failed; original source restored from $backup. Details: $($_.Exception.Message)"
}

Write-Host 'BlitzDX X64.16.3 internal JSR stack-alignment fix applied.' -ForegroundColor Green
Write-Host "Updated: $target"
Write-Host "Backup:  $backup"
Write-Host 'Only compiler\codegen_x64\codegen_x64.cpp was modified.'
