$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$binDir = Join-Path $repoRoot '_release\bin'
$x64Dir = Join-Path $binDir 'x64'
$compiler = Join-Path $x64Dir 'blitzcc.exe'
$source = Join-Path $PSScriptRoot 'X64.25-Pointer-Data-Layout.bb'
$output = Join-Path $x64Dir 'X64.25-Pointer-Data-Layout.exe'
$dataPath = Join-Path $binDir 'X64.25-Pointer-Data-Layout.bin'

foreach ($path in @($compiler,(Join-Path $x64Dir 'linker.dll'),(Join-Path $x64Dir 'runtime.dll'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required x64 file missing: $path" }
}
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Test source missing: $source" }
if (Test-Path -LiteralPath $dataPath) { throw "Refusing to overwrite existing test output: $dataPath" }

Push-Location $binDir
try {
    Write-Host 'Building the x64 pointer-layout smoke test...' -ForegroundColor Cyan
    # Exercise relative input and output paths while source-file compilation
    # changes the process working directory internally.
    & $compiler -o '.\x64\X64.25-Pointer-Data-Layout.exe' '..\..\tests\x64\X64.25-Pointer-Data-Layout.bb'
    if ($LASTEXITCODE -ne 0) { throw "BlitzCC compilation failed with exit code $LASTEXITCODE" }

    $process = Start-Process -FilePath $output -WorkingDirectory $binDir -PassThru -Wait
    if ($process.ExitCode -ne 0) { throw "Pointer-layout smoke test exited with $($process.ExitCode)" }
    if (-not (Test-Path -LiteralPath $dataPath -PathType Leaf)) { throw 'Pointer-layout test output was not created.' }

    $bytes = [IO.File]::ReadAllBytes($dataPath)
    if ($bytes.Length -ne 4) { throw "Expected one 32-bit result, found $($bytes.Length) bytes." }
    $value = [BitConverter]::ToInt32($bytes,0)
    if ($value -ne 1) { throw 'x64 pointer-valued arrays, vectors, or object fields did not round-trip.' }
    Write-Host 'PASS: pointer arrays, vectors, 64-bit object fields, and cleanup.' -ForegroundColor Green
}
finally {
    Remove-Item -LiteralPath $dataPath -Force -ErrorAction SilentlyContinue
    Pop-Location
}
