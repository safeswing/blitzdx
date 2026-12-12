$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$binDir = Join-Path $repoRoot '_release\bin'
$x64Dir = Join-Path $binDir 'x64'
$compiler = Join-Path $x64Dir 'blitzcc.exe'
$source = Join-Path $PSScriptRoot 'X64.27-Mixed-Stack-ABI.bb'
$output = Join-Path $x64Dir 'X64.27-Mixed-Stack-ABI.exe'
$dataPath = Join-Path $binDir 'X64.27-Mixed-Stack-ABI.bin'

foreach ($path in @($compiler,(Join-Path $x64Dir 'linker.dll'),(Join-Path $x64Dir 'runtime.dll'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required x64 file missing: $path" }
}
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Test source missing: $source" }
if (Test-Path -LiteralPath $dataPath) { throw "Refusing to overwrite existing test output: $dataPath" }

Push-Location $binDir
try {
    Write-Host 'Building the x64 mixed stack-ABI smoke test...' -ForegroundColor Cyan
    & $compiler -o $output $source
    if ($LASTEXITCODE -ne 0) { throw "BlitzCC compilation failed with exit code $LASTEXITCODE" }

    $process = Start-Process -FilePath $output -WorkingDirectory $binDir -PassThru -Wait
    if ($process.ExitCode -ne 0) { throw "Mixed stack-ABI test exited with $($process.ExitCode)" }
    if (-not (Test-Path -LiteralPath $dataPath -PathType Leaf)) { throw 'Mixed stack-ABI result was not created.' }

    $bytes = [IO.File]::ReadAllBytes($dataPath)
    if ($bytes.Length -ne 8) { throw "Expected two 32-bit results, found $($bytes.Length) bytes." }
    $calleeResult = [BitConverter]::ToInt32($bytes,0)
    $callerResult = [BitConverter]::ToInt32($bytes,4)
    if ($calleeResult -ne 1 -or $callerResult -ne 1) {
        throw "Mixed x64 ABI round-trip failed (callee=$calleeResult, caller=$callerResult)."
    }
    Write-Host 'PASS: mixed register/stack parameters, float return, and string pointer return.' -ForegroundColor Green
}
finally {
    Remove-Item -LiteralPath $dataPath -Force -ErrorAction SilentlyContinue
    Pop-Location
}
