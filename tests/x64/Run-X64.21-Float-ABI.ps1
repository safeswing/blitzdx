$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$binDir = Join-Path $repoRoot '_release\bin'
$x64Dir = Join-Path $binDir 'x64'
$compiler = Join-Path $x64Dir 'blitzcc.exe'
$source = Join-Path $PSScriptRoot 'X64.21-Float-ABI.bb'
$output = Join-Path $x64Dir 'X64.21-Float-ABI.exe'
$dataPath = Join-Path $binDir 'X64.21-Float-ABI.bin'

foreach ($path in @($compiler,(Join-Path $x64Dir 'linker.dll'),(Join-Path $x64Dir 'runtime.dll'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required x64 file missing: $path" }
}
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Test source missing: $source" }
if (Test-Path -LiteralPath $dataPath) { throw "Refusing to overwrite existing test output: $dataPath" }

$previousRenderer = [Environment]::GetEnvironmentVariable('BLITZDX_RENDERER','Process')
Push-Location $binDir
try {
    [Environment]::SetEnvironmentVariable('BLITZDX_RENDERER','directx12','Process')
    Write-Host 'Building the x64 float ABI smoke test...' -ForegroundColor Cyan
    & $compiler -o $output $source
    if ($LASTEXITCODE -ne 0) { throw "BlitzCC compilation failed with exit code $LASTEXITCODE" }

    Write-Host 'Launching the test. It displays PASS/FAIL and exits after a short delay.' -ForegroundColor Yellow
    $process = Start-Process -FilePath $output -WorkingDirectory $binDir -PassThru
    if (-not $process.WaitForExit(60000)) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
        throw 'Float ABI smoke test did not exit within 60 seconds.'
    }
    if ($process.ExitCode -ne 0) { throw "Float ABI smoke test exited with $($process.ExitCode)" }
    if (-not (Test-Path -LiteralPath $dataPath -PathType Leaf)) { throw 'Float IO test output was not created.' }

    $bytes = [IO.File]::ReadAllBytes($dataPath)
    if ($bytes.Length -ne 4) { throw "Expected one 32-bit float in the file, found $($bytes.Length) bytes." }
    $value = [BitConverter]::ToSingle($bytes,0)
    if ([Math]::Abs($value - 1.0) -gt 0.01) { throw "Expected Sin(90) to round-trip as 1.0; got $value." }
    Write-Host 'PASS: generated float ABI, Sin runtime call, mixed integer/float/pointer parameters, float stream IO, and conversions.' -ForegroundColor Green
}
finally {
    [Environment]::SetEnvironmentVariable('BLITZDX_RENDERER',$previousRenderer,'Process')
    Remove-Item -LiteralPath $dataPath -Force -ErrorAction SilentlyContinue
    Pop-Location
}
