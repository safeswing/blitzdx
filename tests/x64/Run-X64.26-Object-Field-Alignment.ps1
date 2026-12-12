$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$binDir = Join-Path $repoRoot '_release\bin'
$x64Dir = Join-Path $binDir 'x64'
$compiler = Join-Path $x64Dir 'blitzcc.exe'
$source = Join-Path $PSScriptRoot 'X64.26-Object-Field-Alignment.bb'
$output = Join-Path $x64Dir 'X64.26-Object-Field-Alignment.exe'
$dataPath = Join-Path $binDir 'X64.26-Object-Field-Alignment.bin'

foreach ($path in @($compiler,(Join-Path $x64Dir 'linker.dll'),(Join-Path $x64Dir 'runtime.dll'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required x64 file missing: $path" }
}
if (Test-Path -LiteralPath $dataPath) { throw "Refusing to overwrite existing test output: $dataPath" }

Push-Location $binDir
try {
    Write-Host 'Building the x64 object-field alignment smoke test...' -ForegroundColor Cyan
    & $compiler -o $output $source
    if ($LASTEXITCODE -ne 0) { throw "BlitzCC compilation failed with exit code $LASTEXITCODE" }

    $process = Start-Process -FilePath $output -WorkingDirectory $binDir -PassThru -Wait
    if ($process.ExitCode -ne 0) { throw "Object-field alignment smoke test exited with $($process.ExitCode)" }
    if (-not (Test-Path -LiteralPath $dataPath -PathType Leaf)) { throw 'Object-field alignment result was not created.' }

    $bytes = [IO.File]::ReadAllBytes($dataPath)
    if ($bytes.Length -ne 4) { throw "Expected one 32-bit result, found $($bytes.Length) bytes." }
    $value = [BitConverter]::ToInt32($bytes,0)
    if ($value -ne 1) { throw 'x64 pooled object fields did not round-trip.' }
    Write-Host 'PASS: 700 pooled objects keep pointer fields aligned and intact.' -ForegroundColor Green
}
finally {
    Remove-Item -LiteralPath $dataPath -Force -ErrorAction SilentlyContinue
    Pop-Location
}
