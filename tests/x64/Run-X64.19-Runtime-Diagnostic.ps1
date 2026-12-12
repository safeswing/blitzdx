$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$compilerBinDir = Join-Path $repoRoot '_release\bin'
$x64BinDir = Join-Path $compilerBinDir 'x64'
$compiler = Join-Path $x64BinDir 'blitzcc.exe'
$source = Join-Path $PSScriptRoot 'X64.19-Runtime-Diagnostic.bb'
$output = Join-Path $x64BinDir 'X64.19-Runtime-Diagnostic.exe'
$exitPath = Join-Path $compilerBinDir 'X64.19-Diagnostic-ExitCode.txt'

function Get-PeMachine {
    param([Parameter(Mandatory = $true)][string]$Path)
    $stream = $null
    $reader = $null
    try {
        $stream = [System.IO.File]::OpenRead($Path)
        $reader = [System.IO.BinaryReader]::new($stream)
        if ($reader.ReadUInt16() -ne 0x5A4D) { throw "Invalid DOS/PE header: $Path" }
        $stream.Position = 0x3C
        $peOffset = $reader.ReadInt32()
        if ($peOffset -lt 64 -or $peOffset -gt ($stream.Length - 6)) { throw "Invalid PE header offset: $Path" }
        $stream.Position = $peOffset
        if ($reader.ReadUInt32() -ne 0x00004550) { throw "Missing PE signature: $Path" }
        return $reader.ReadUInt16()
    }
    finally {
        if ($reader) { $reader.Dispose() }
        elseif ($stream) { $stream.Dispose() }
    }
}

if (-not (Test-Path -LiteralPath $compilerBinDir -PathType Container)) { throw "Compiler directory missing: $compilerBinDir" }
if (-not (Test-Path -LiteralPath $x64BinDir -PathType Container)) { throw "x64 output directory missing: $x64BinDir" }
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Diagnostic source missing: $source" }

$requiredBinaries = @('blitzcc.exe','linker.dll','runtime.dll','FreeImage.dll','fmod.dll','D3DX9_43.dll')
Write-Host 'Checking X64.19 diagnostic dependencies...' -ForegroundColor Cyan
foreach ($name in $requiredBinaries) {
    $path = Join-Path $x64BinDir $name
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required x64 runtime binary missing: $path" }
    $machine = Get-PeMachine -Path $path
    if ($machine -ne 0x8664) { throw ('Wrong PE architecture for {0}: 0x{1:X4}; expected AMD64.' -f $name,$machine) }
    Write-Host ('  PASS  {0} [AMD64]' -f $name) -ForegroundColor Green
}

$assetNames = @('X64.19-Pixel.png','X64.19-Silent.wav','X64.19-Triangle.x')
$previousRenderer = [Environment]::GetEnvironmentVariable('BLITZDX_RENDERER','Process')
$runExitCode = $null

Push-Location $compilerBinDir
try {
    Remove-Item -LiteralPath $exitPath -Force -ErrorAction SilentlyContinue

    foreach ($assetName in $assetNames) {
        $assetSource = Join-Path (Join-Path $PSScriptRoot 'assets') $assetName
        if (-not (Test-Path -LiteralPath $assetSource -PathType Leaf)) {
            throw "X64.19 asset missing. Install the original X64.19 Runtime Integration patch first: $assetSource"
        }
        Copy-Item -LiteralPath $assetSource -Destination (Join-Path $compilerBinDir $assetName) -Force
    }

    Write-Host ''
    Write-Host 'Building X64.19 runtime diagnostic...' -ForegroundColor Cyan
    Write-Host "Compiler: $compiler"
    Write-Host "Output:   $output"
    & $compiler -o $output $source
    $compileExitCode = $LASTEXITCODE
    if ($compileExitCode -ne 0) { throw "BlitzCC compilation failed with exit code $compileExitCode" }
    if (-not (Test-Path -LiteralPath $output -PathType Leaf)) { throw "Expected diagnostic executable was not created: $output" }

    [Environment]::SetEnvironmentVariable('BLITZDX_RENDERER','directx12','Process')
    Write-Host ''
    Write-Host 'Launching diagnostic. Watch the on-screen checkpoint before each subsystem operation.' -ForegroundColor Cyan
    Write-Host 'The stage logger performs graphics calls only; it does not write a stage file.' -ForegroundColor Yellow
    & $output
    $runExitCode = $LASTEXITCODE
    Set-Content -LiteralPath $exitPath -Value ([string]$runExitCode) -Encoding ASCII

    Write-Host ''
    $runExitCodeUnsigned = [BitConverter]::ToUInt32([BitConverter]::GetBytes([int]$runExitCode), 0)
    Write-Host ('Diagnostic process exit code: {0} (0x{1:X8})' -f $runExitCode, $runExitCodeUnsigned) -ForegroundColor Yellow
    Write-Host 'The last visible CHECKPOINT in the diagnostic window identifies the operation that was about to run.' -ForegroundColor Cyan
    if ($runExitCode -ne 0) {
        Write-Warning 'The diagnostic crashed or exited abnormally. The exit code is preserved above; use the last visible checkpoint to localize the failing operation.'
    }
    else {
        Write-Host 'Diagnostic executable exited normally.' -ForegroundColor Green
    }
}
finally {
    [Environment]::SetEnvironmentVariable('BLITZDX_RENDERER',$previousRenderer,'Process')
    foreach ($assetName in $assetNames) {
        $stagedAsset = Join-Path $compilerBinDir $assetName
        if (Test-Path -LiteralPath $stagedAsset -PathType Leaf) { Remove-Item -LiteralPath $stagedAsset -Force }
    }
    foreach ($tempName in @('X64.19-IO-Test.txt','X64.19-IO-Test-Copy.txt')) {
        $tempPath = Join-Path $compilerBinDir $tempName
        if (Test-Path -LiteralPath $tempPath -PathType Leaf) { Remove-Item -LiteralPath $tempPath -Force }
    }
    Pop-Location
}
