[CmdletBinding()]
param(
    [string]$RepoRoot = $PSScriptRoot
)

$ErrorActionPreference = 'Stop'
$root = [System.IO.Path]::GetFullPath($RepoRoot)
$cl = Get-Command cl.exe -ErrorAction SilentlyContinue
if (-not $cl) {
    throw 'cl.exe was not found. Run this script from the Visual Studio 2026 x64 Native Tools PowerShell or Developer PowerShell.'
}
if ($env:VSCMD_ARG_TGT_ARCH -and $env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
    throw "The active Visual Studio target is '$env:VSCMD_ARG_TGT_ARCH'. Open an x64 Native Tools shell and rerun."
}

$required = @(
    'compiler\assem_x64\tests\encoder_x64_tests.cpp',
    'compiler\assem_x64\tests\encoder_x64_x64_14_tests.cpp',
    'compiler\assem_x64\tests\encoder_x64_x64_15_tests.cpp',
    'compiler\assem_x64\tests\assem_x64_tests.cpp',
    'compiler\codegen_x64\tests\codegen_x64_tests.cpp'
)
foreach ($relative in $required) {
    if (-not (Test-Path -LiteralPath (Join-Path $root $relative) -PathType Leaf)) {
        throw "Required test source is missing: $relative"
    }
}

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$buildRoot = Join-Path $env:TEMP "BlitzDX-X64.17-Tests-$stamp"
New-Item -ItemType Directory -Path $buildRoot -Force | Out-Null

function Invoke-X64Test {
    param(
        [string]$Name,
        [string[]]$Sources
    )

    $outputDirectory = Join-Path $buildRoot $Name
    New-Item -ItemType Directory -Path $outputDirectory -Force | Out-Null
    $exe = Join-Path $outputDirectory "$Name.exe"
    $sourcePaths = @($Sources | ForEach-Object { Join-Path $root $_ })
    $arguments = @(
        '/nologo',
        '/EHsc',
        '/std:c++14',
        '/W3',
        '/D_CRT_SECURE_NO_WARNINGS',
        "/I$root",
        "/Fe$exe",
        "/Fo$outputDirectory\",
        "/Fd$outputDirectory\$Name.pdb"
    ) + $sourcePaths

    Write-Host "`n=== Building $Name ===" -ForegroundColor Cyan
    & $cl.Source @arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Name compilation failed with exit code $LASTEXITCODE."
    }

    Write-Host "=== Running $Name ===" -ForegroundColor Cyan
    & $exe
    if ($LASTEXITCODE -ne 0) {
        throw "$Name failed with exit code $LASTEXITCODE."
    }
}

Push-Location $root
try {
    Invoke-X64Test 'encoder_x64_tests' @(
        'compiler\assem_x64\tests\encoder_x64_tests.cpp',
        'compiler\assem_x64\encoder_x64.cpp'
    )
    Invoke-X64Test 'encoder_x64_x64_14_tests' @(
        'compiler\assem_x64\tests\encoder_x64_x64_14_tests.cpp',
        'compiler\assem_x64\encoder_x64.cpp'
    )
    Invoke-X64Test 'encoder_x64_x64_15_tests' @(
        'compiler\assem_x64\tests\encoder_x64_x64_15_tests.cpp',
        'compiler\assem_x64\encoder_x64.cpp'
    )
    Invoke-X64Test 'assem_x64_tests' @(
        'compiler\assem_x64\tests\assem_x64_tests.cpp',
        'compiler\assem_x64\assem_x64.cpp',
        'compiler\assem_x64\encoder_x64.cpp'
    )
    Invoke-X64Test 'codegen_x64_tests' @(
        'compiler\codegen_x64\tests\codegen_x64_tests.cpp',
        'compiler\codegen_x64\codegen_x64.cpp',
        'compiler\assem_x64\assem_x64.cpp',
        'compiler\assem_x64\encoder_x64.cpp'
    )
}
finally {
    Pop-Location
}

Write-Host "`nAll X64.17 x64 encoder, assembler, and code-generator regression suites passed." -ForegroundColor Green
Write-Host "Test binaries and object files: $buildRoot"
