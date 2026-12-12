$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$binDir = Join-Path $repoRoot '_release\bin'
$x64Dir = Join-Path $binDir 'x64'
$compiler = Join-Path $x64Dir 'blitzcc.exe'
$source = Join-Path $PSScriptRoot 'X64.22-Variable-Shifts.bb'
$output = Join-Path $x64Dir 'X64.22-Variable-Shifts.exe'
$dataPath = Join-Path $binDir 'X64.22-Variable-Shifts.bin'

foreach ($path in @($compiler,(Join-Path $x64Dir 'linker.dll'),(Join-Path $x64Dir 'runtime.dll'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required x64 file missing: $path" }
}
if (Test-Path -LiteralPath $dataPath) { throw "Refusing to overwrite existing test output: $dataPath" }

Push-Location $binDir
try {
    Write-Host 'Building the x64 variable-shift smoke test...' -ForegroundColor Cyan
    & $compiler -o $output $source
    if ($LASTEXITCODE -ne 0) { throw "BlitzCC compilation failed with exit code $LASTEXITCODE" }

    $process = Start-Process -FilePath $output -WorkingDirectory $binDir -PassThru -Wait
    if ($process.ExitCode -ne 0) { throw "Variable-shift smoke test exited with $($process.ExitCode)" }
    if (-not (Test-Path -LiteralPath $dataPath -PathType Leaf)) { throw 'Shift test output was not created.' }

    $bytes = [IO.File]::ReadAllBytes($dataPath)
    if ($bytes.Length -ne 12) { throw "Expected three 32-bit results, found $($bytes.Length) bytes." }
    $actual = @(
        [BitConverter]::ToInt32($bytes,0),
        [BitConverter]::ToInt32($bytes,4),
        [BitConverter]::ToInt32($bytes,8)
    )
    $expected = @(40,2,-4)
    for ($i = 0; $i -lt $expected.Length; ++$i) {
        if ($actual[$i] -ne $expected[$i]) { throw "Shift result $i was $($actual[$i]); expected $($expected[$i])." }
    }
    Write-Host 'PASS: runtime SHL, SHR, and signed SAR with variable counts.' -ForegroundColor Green
}
finally {
    Remove-Item -LiteralPath $dataPath -Force -ErrorAction SilentlyContinue
    Pop-Location
}
