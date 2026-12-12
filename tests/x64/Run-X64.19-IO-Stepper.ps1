$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$binDir = Join-Path $repoRoot '_release\bin'
$x64Dir = Join-Path $binDir 'x64'
$compiler = Join-Path $x64Dir 'blitzcc.exe'
$source = Join-Path $PSScriptRoot 'X64.19-IO-Stepper.bb'
$output = Join-Path $x64Dir 'X64.19-IO-Stepper.exe'
$ioPath = Join-Path $binDir 'X64.19-IO-Stepper.txt'

foreach ($path in @($compiler,(Join-Path $x64Dir 'linker.dll'),(Join-Path $x64Dir 'runtime.dll'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required x64 file missing: $path" }
}
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Test source missing: $source" }

$previousRenderer = [Environment]::GetEnvironmentVariable('BLITZDX_RENDERER','Process')
Push-Location $binDir
try {
    [Environment]::SetEnvironmentVariable('BLITZDX_RENDERER','directx12','Process')
    Remove-Item -LiteralPath $ioPath -Force -ErrorAction SilentlyContinue

    Write-Host 'Building X64.19 file-stream stepper...' -ForegroundColor Cyan
    Write-Host "Compiler: $compiler"
    & $compiler -o $output $source
    $compileCode = $LASTEXITCODE
    if ($compileCode -ne 0) { throw "BlitzCC compilation failed with exit code $compileCode" }

    Write-Host 'Launching test. Note the LAST visible CHECKPOINT before it exits or crashes.' -ForegroundColor Yellow
    & $output
    $runCode = $LASTEXITCODE
    $unsigned = [BitConverter]::ToUInt32([BitConverter]::GetBytes([int]$runCode),0)

    Write-Host "`nProcess exit code: $runCode (0x$('{0:X8}' -f $unsigned))"
    if (Test-Path -LiteralPath $ioPath -PathType Leaf) {
        $item = Get-Item -LiteralPath $ioPath
        Write-Host "Output file exists: $($item.Length) bytes"
        if ($item.Length -gt 0) {
            Write-Host 'Output file contents:'
            Get-Content -LiteralPath $ioPath
        } else {
            Write-Host 'Output file is empty.'
        }
    } else {
        Write-Host 'Output file was not created.'
    }
    Write-Host 'Do not infer a PASS from the file existing. Report the last visible checkpoint and this exit code.' -ForegroundColor Yellow
}
finally {
    [Environment]::SetEnvironmentVariable('BLITZDX_RENDERER',$previousRenderer,'Process')
    Pop-Location
}
