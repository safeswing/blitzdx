$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$compilerBinDir = Join-Path $repoRoot '_release\bin'
$x64BinDir = Join-Path $compilerBinDir 'x64'
$compiler = Join-Path $x64BinDir 'blitzcc.exe'
$source = Join-Path $PSScriptRoot 'X64.19-Runtime-Integration.bb'
$output = Join-Path $x64BinDir 'X64.19-Runtime-Integration.exe'

function Get-PeMachine {
    param([Parameter(Mandatory = $true)][string]$Path)

    $stream = $null
    $reader = $null
    try {
        $stream = [System.IO.File]::OpenRead($Path)
        $reader = [System.IO.BinaryReader]::new($stream)

        if ($reader.ReadUInt16() -ne 0x5A4D) {
            throw "Invalid DOS/PE header: $Path"
        }

        $stream.Position = 0x3C
        $peOffset = $reader.ReadInt32()
        if ($peOffset -lt 64 -or $peOffset -gt ($stream.Length - 6)) {
            throw "Invalid PE header offset in: $Path"
        }

        $stream.Position = $peOffset
        if ($reader.ReadUInt32() -ne 0x00004550) {
            throw "Missing PE signature: $Path"
        }

        return $reader.ReadUInt16()
    }
    finally {
        if ($reader) { $reader.Dispose() }
        elseif ($stream) { $stream.Dispose() }
    }
}

if (-not (Test-Path -LiteralPath $compilerBinDir -PathType Container)) {
    throw "Compiler working directory was not found: $compilerBinDir"
}
if (-not (Test-Path -LiteralPath $x64BinDir -PathType Container)) {
    throw "Native x64 output directory was not found: $x64BinDir"
}
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
    throw "X64.19 test source was not found: $source"
}

# BlitzCC resolves linker.dll relative to the current directory. Running from
# _release\bin makes ..\bin\x64\linker.dll resolve to _release\bin\x64.
$requiredBinaries = @(
    'blitzcc.exe',
    'linker.dll',
    'runtime.dll',
    'FreeImage.dll',
    'fmod.dll',
    'D3DX9_43.dll'
)

Write-Host 'Checking X64.19 runtime dependencies and PE machine types...' -ForegroundColor Cyan
foreach ($name in $requiredBinaries) {
    $path = Join-Path $x64BinDir $name
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required x64 runtime binary is missing: $path`nBuild/stage the dependency using build\X64Dependencies.props and bbruntime_dll post-build steps."
    }

    $machine = Get-PeMachine -Path $path
    if ($machine -ne 0x8664) {
        throw ('Wrong PE architecture for {0}: machine 0x{1:X4}; expected AMD64 0x8664.' -f $name, $machine)
    }
    Write-Host ('  PASS  {0}  [AMD64]' -f $name) -ForegroundColor Green
}

$assetNames = @(
    'X64.19-Pixel.png',
    'X64.19-Silent.wav',
    'X64.19-Triangle.x'
)

$previousRenderer = [Environment]::GetEnvironmentVariable('BLITZDX_RENDERER', 'Process')
Push-Location $compilerBinDir
try {
    foreach ($assetName in $assetNames) {
        $assetSource = Join-Path (Join-Path $PSScriptRoot 'assets') $assetName
        if (-not (Test-Path -LiteralPath $assetSource -PathType Leaf)) {
            throw "X64.19 test asset is missing: $assetSource"
        }
        Copy-Item -LiteralPath $assetSource -Destination (Join-Path $compilerBinDir $assetName) -Force
    }

    Write-Host ''
    Write-Host 'Building X64.19 runtime integration test...' -ForegroundColor Cyan
    Write-Host "Compiler: $compiler"
    Write-Host "Output:   $output"

    & $compiler -o $output $source
    $compileExitCode = $LASTEXITCODE
    if ($compileExitCode -ne 0) {
        throw "BlitzCC compilation failed with exit code $compileExitCode"
    }
    if (-not (Test-Path -LiteralPath $output -PathType Leaf)) {
        throw "BlitzCC did not produce the expected executable: $output"
    }

    # The runtime defaults to DX12. Set it explicitly for this integration pass.
    [Environment]::SetEnvironmentVariable('BLITZDX_RENDERER', 'directx12', 'Process')
    Write-Host 'Launching the runtime test. Read the PASS/FAIL summary in its window.' -ForegroundColor Cyan
    & $output
    $runExitCode = $LASTEXITCODE
    if ($runExitCode -ne 0) {
        throw "X64.19 runtime executable exited with code $runExitCode"
    }

    Write-Host ''
    Write-Host 'X64.19 executable closed. Confirm the test-window summary before marking this milestone passed.' -ForegroundColor Yellow
}
finally {
    [Environment]::SetEnvironmentVariable('BLITZDX_RENDERER', $previousRenderer, 'Process')
    foreach ($assetName in $assetNames) {
        $stagedAsset = Join-Path $compilerBinDir $assetName
        if (Test-Path -LiteralPath $stagedAsset -PathType Leaf) {
            Remove-Item -LiteralPath $stagedAsset -Force
        }
    }
    foreach ($tempName in @('X64.19-IO-Test.txt', 'X64.19-IO-Test-Copy.txt')) {
        $tempPath = Join-Path $compilerBinDir $tempName
        if (Test-Path -LiteralPath $tempPath -PathType Leaf) {
            Remove-Item -LiteralPath $tempPath -Force
        }
    }
    Pop-Location
}
