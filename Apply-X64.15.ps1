$ErrorActionPreference = 'Stop'
$root = (Get-Location).Path

if (-not (Test-Path -LiteralPath (Join-Path $root 'blitz3dx.sln')) -or
    -not (Test-Path -LiteralPath (Join-Path $root 'linker\linker.cpp'))) {
    throw 'Run this script from the BlitzDX repository root (the folder containing blitz3dx.sln).'
}

$targets = @(
    'linker\linker.h',
    'linker\linker.cpp',
    'blitz\libs.cpp',
    'bbruntime_dll\bbruntime_dll.cpp',
    'bbruntime_dll\bbruntime_dll.h'
)
foreach ($path in $targets) {
    if (-not (Test-Path -LiteralPath (Join-Path $root $path))) {
        throw "Required source file not found: $path"
    }
}

foreach ($path in @(
    'linker\module_format.h',
    'linker\linker_x64.inl',
    'bbruntime_dll\runtime_x64.inl',
    'compiler\assem_x64\encoder_x64.h',
    'compiler\assem_x64\encoder_x64.cpp',
    'compiler\assem_x64\assem_x64.cpp',
    'compiler\codegen_x64\codegen_x64.cpp'
)) {
    if (-not (Test-Path -LiteralPath (Join-Path $root $path))) {
        throw "Missing X64.15 overlay file. Extract the ZIP into the repository root first: $path"
    }
}

function Read-SourceFile([string]$RelativePath) {
    $bytes = [System.IO.File]::ReadAllBytes((Join-Path $root $RelativePath))
    $hasBom = ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF)
    $offset = if ($hasBom) { 3 } else { 0 }
    $text = [System.Text.Encoding]::UTF8.GetString($bytes, $offset, $bytes.Length - $offset)
    $newline = if ($text.Contains("`r`n")) { "`r`n" } else { "`n" }
    return [pscustomobject]@{ Text = $text; HasBom = $hasBom; Newline = $newline }
}

function Replace-ExactOnce([string]$Text, [string]$Old, [string]$New, [string]$Label) {
    $first = $Text.IndexOf($Old, [System.StringComparison]::Ordinal)
    if ($first -lt 0) { throw "Could not find expected source block: $Label. No files have been modified." }
    $second = $Text.IndexOf($Old, $first + $Old.Length, [System.StringComparison]::Ordinal)
    if ($second -ge 0) { throw "Source block is ambiguous (appears more than once): $Label. No files have been modified." }
    return $Text.Substring(0, $first) + $New + $Text.Substring($first + $Old.Length)
}

$pending = @{}
$states = @{}
foreach ($path in $targets) {
    $state = Read-SourceFile $path
    $pending[$path] = $state.Text
    $states[$path] = $state
}

# Keep the runtime's exported address API pointer-width-safe (the X64.8 prerequisite).
$path = 'bbruntime_dll\bbruntime_dll.h'
$t = $pending[$path]
$n = $states[$path].Newline
if ($t -notmatch 'std::uintptr_t\s+symValue') {
    $t = Replace-ExactOnce $t 'virtual int symValue( const char *sym );' 'virtual std::uintptr_t symValue( const char *sym );' 'runtime pointer-width API declaration'
}
if ($t -notmatch '#include <cstdint>') {
    $t = Replace-ExactOnce $t '#include <windows.h>' ('#include <windows.h>' + $n + '#include <cstdint>') 'runtime pointer-width header include'
}
$pending[$path] = $t

# linker.h: preserve the old x86 interface and add optional width-aware hooks.
$path = 'linker\linker.h'
$t = $pending[$path]
$n = $states[$path].Newline
$t = Replace-ExactOnce $t '#define LINKER_H' ('#define LINKER_H' + $n + $n + '#include <cstdint>') 'linker.h include guard'
$old = 'virtual bool findSymbol( const char *sym,int *pc )=0;'
$new = @(
'virtual bool findSymbol( const char *sym,int *pc )=0;',
'',
'    // Width-aware extensions. Default implementations preserve the legacy Win32 ABI.',
'    virtual bool addSymbolAddress( const char *sym,std::uintptr_t address ){',
'        return addSymbol( sym,static_cast<int>( static_cast<std::uint32_t>( address ) ) );',
'    }',
'    virtual bool addReloc64( const char *sym,int offset,std::int64_t addend ){',
'        (void)sym; (void)offset; (void)addend; return false;',
'    }',
'    virtual bool findSymbolAddress( const char *sym,std::uintptr_t *address ){',
'        if( !address ) return false;',
'        int value=0;',
'        if( !findSymbol( sym,&value ) ) return false;',
'        *address=static_cast<std::uintptr_t>( static_cast<std::uint32_t>( value ) );',
'        return true;',
'    }'
) -join $n
$t = Replace-ExactOnce $t $old $new 'Module width-aware extension points'
$pending[$path] = $t

# linker.cpp: select a dedicated PE32+ linker implementation on x64 only.
$path = 'linker\linker.cpp'
$t = $pending[$path]
$n = $states[$path].Newline
$t = Replace-ExactOnce $t '#include "image_util.h"' ('#ifdef _WIN64' + $n + '#include "linker_x64.inl"' + $n + '#else' + $n + '#include "image_util.h"') 'linker PE32+ branch'
$t = $t.TrimEnd([char[]]@("`r", "`n")) + $n + '#endif // _WIN64' + $n
$pending[$path] = $t

# bbruntime_dll.cpp: make Runtime::symValue pointer-width-safe here (do not require a separately applied X64.8 patch),
# then keep the old 32-bit resource loader intact and route x64 to the v1 payload parser.
$path = 'bbruntime_dll\bbruntime_dll.cpp'
$t = $pending[$path]
$n = $states[$path].Newline
if ($t -notmatch '#include <cstdint>') {
    $t = Replace-ExactOnce $t '#include <map>' ('#include <map>' + $n + '#include <cstdint>') 'runtime pointer-width implementation include'
}
if ($t -notmatch 'std::uintptr_t\s+Runtime::symValue') {
    $oldPattern = '(?ms)^int Runtime::symValue\( const char \*sym \)\s*\{\s*map<const char\*,void\*>::iterator it=syms\.find\( sym \);\s*if\( it!=syms\.end\(\) \) return \(int\)it->second;\s*return -1;\s*\}'
    $matches = [System.Text.RegularExpressions.Regex]::Matches($t, $oldPattern)
    if ($matches.Count -ne 1) {
        throw "Expected exactly one legacy Runtime::symValue implementation; found $($matches.Count). No files have been modified."
    }
    $new = @'
std::uintptr_t Runtime::symValue( const char *sym ){
	map<const char*,void*>::iterator it=syms.find( sym );
	if( it!=syms.end() ) return reinterpret_cast<std::uintptr_t>(it->second);
	return static_cast<std::uintptr_t>(-1);
}
'@
    $match = $matches[0]
    $t = $t.Substring(0, $match.Index) + $new.TrimEnd("`r", "`n") + $t.Substring($match.Index + $match.Length)
}
$t = Replace-ExactOnce $t 'static void *module_pc;' ('#ifdef _WIN64' + $n + '#include "runtime_x64.inl"' + $n + '#else' + $n + 'static void *module_pc;') 'runtime x64 loader branch'
$t = $t.TrimEnd([char[]]@("`r", "`n")) + $n + '#endif // _WIN64' + $n
$pending[$path] = $t

# libs.cpp: don't truncate addresses returned by the x64 runtime DLL.
$path = 'blitz\libs.cpp'
$t = $pending[$path]
$n = $states[$path].Newline
$t = Replace-ExactOnce $t '#include <iomanip>' ('#include <iomanip>' + $n + '#include <cstdint>') 'libs.cpp pointer-width include'
$t = Replace-ExactOnce $t 'int pc=runtimeLib->symValue(sym);' 'std::uintptr_t pc=runtimeLib->symValue(sym);' 'runtime symbol address variable'
$t = Replace-ExactOnce $t 'runtimeModule->addSymbol( ("_"+s).c_str(),pc );' 'runtimeModule->addSymbolAddress( ("_"+s).c_str(),pc );' 'runtime internal symbol registration'
$t = Replace-ExactOnce $t 'runtimeModule->addSymbol( ("_f"+n).c_str(),pc );' 'runtimeModule->addSymbolAddress( ("_f"+n).c_str(),pc );' 'runtime function symbol registration'
$pending[$path] = $t

# Preflight was completed for every change. Back up originals outside the repository,
# then write atomically per file while preserving UTF-8 BOM and newline style.
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$backupRoot = Join-Path $env:TEMP ("BlitzDX-X64.15-" + $stamp)
foreach ($path in $targets) {
    $full = Join-Path $root $path
    $backup = Join-Path $backupRoot $path
    New-Item -ItemType Directory -Path (Split-Path -Parent $backup) -Force | Out-Null
    Copy-Item -LiteralPath $full -Destination $backup -Force
}

try {
    foreach ($path in $targets) {
        $state = $states[$path]
        $encoding = [System.Text.UTF8Encoding]::new($state.HasBom)
        $tempPath = (Join-Path $root ($path + '.x64.15.tmp'))
        [System.IO.File]::WriteAllText($tempPath, $pending[$path], $encoding)
        Move-Item -LiteralPath $tempPath -Destination (Join-Path $root $path) -Force
    }
}
catch {
    foreach ($path in $targets) {
        $backup = Join-Path $backupRoot $path
        if (Test-Path -LiteralPath $backup) {
            Copy-Item -LiteralPath $backup -Destination (Join-Path $root $path) -Force
        }
        $tempPath = Join-Path $root ($path + '.x64.15.tmp')
        if (Test-Path -LiteralPath $tempPath) { Remove-Item -LiteralPath $tempPath -Force }
    }
    throw
}

Write-Host 'BlitzDX X64.15 linker/runtime integration applied.' -ForegroundColor Green
Write-Host 'Modified: linker/linker.h, linker/linker.cpp, blitz/libs.cpp, bbruntime_dll/bbruntime_dll.cpp, bbruntime_dll/bbruntime_dll.h'
Write-Host 'Added: linker/module_format.h, linker/linker_x64.inl, bbruntime_dll/runtime_x64.inl'
Write-Host 'X64-only path: PE32+ runtime entry point, versioned resource payload, REL32 and ABS64 relocations.'
Write-Host 'Win32 linker and runtime loader remain on their original code paths.'
Write-Host "Backups: $backupRoot"
Write-Host 'Next: run git diff --check, then rebuild Debug x64.'
