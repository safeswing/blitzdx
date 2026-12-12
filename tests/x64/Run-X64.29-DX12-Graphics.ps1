$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$binDir = Join-Path $repoRoot '_release\bin'
$x64Dir = Join-Path $binDir 'x64'
$compiler = Join-Path $x64Dir 'blitzcc.exe'
$source = Join-Path $PSScriptRoot 'X64.29-DX12-Graphics.bb'
$output = Join-Path $x64Dir 'X64.29-DX12-Graphics.exe'
$stageNames = @('START','GRAPHICS3D','SCENE_RENDERED','2D_PRESENTED','END_GRAPHICS')
$stagePaths = @($stageNames | ForEach-Object { Join-Path $binDir "X64.29-$_.result" })

foreach ($path in @($compiler,(Join-Path $x64Dir 'linker.dll'),(Join-Path $x64Dir 'runtime.dll'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required x64 file missing: $path" }
}
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Test source missing: $source" }
foreach ($stagePath in $stagePaths) {
    if (Test-Path -LiteralPath $stagePath) { throw "Refusing to overwrite existing test result: $stagePath" }
}

$previousRenderer = [Environment]::GetEnvironmentVariable('BLITZDX_RENDERER','Process')
$testProcess = $null
Push-Location $binDir
try {
    Write-Host 'Building the X64.29 DX12 graphics smoke test...' -ForegroundColor Cyan
    & $compiler -o $output $source
    if ($LASTEXITCODE -ne 0) { throw "BlitzCC compilation failed with exit code $LASTEXITCODE" }
    if (-not (Test-Path -LiteralPath $output -PathType Leaf)) { throw "BlitzCC did not produce $output" }

    [Environment]::SetEnvironmentVariable('BLITZDX_RENDERER','directx12','Process')
    $testProcess = Start-Process -FilePath $output -WorkingDirectory $binDir -PassThru
    if (-not $testProcess.WaitForExit(45000)) {
        $testProcess.Kill()
        $testProcess.WaitForExit()
        $partial = @($stageNames | Where-Object { Test-Path -LiteralPath (Join-Path $binDir "X64.29-$_.result") })
        $lastStage = if ($partial.Count) { $partial[-1] } else { '(no stage marker)' }
        throw "X64.29 graphics test timed out after 45 seconds. Last completed stage: $lastStage"
    }
    if ($testProcess.ExitCode -ne 0) { throw "X64.29 graphics test exited with code $($testProcess.ExitCode)" }
    $missingStages = @($stageNames | Where-Object { -not (Test-Path -LiteralPath (Join-Path $binDir "X64.29-$_.result") -PathType Leaf) })
    if ($missingStages.Count) {
        throw "X64.29 graphics test missed stages: $($missingStages -join ', '). Completed: $(@($stageNames | Where-Object { Test-Path -LiteralPath (Join-Path $binDir "X64.29-$_.result") }) -join ', ')"
    }
    Write-Host 'PASS: DX12 Graphics3D initialization, 3D render/present, 2D draw/present, and EndGraphics.' -ForegroundColor Green
}
finally {
    if ($testProcess -and -not $testProcess.HasExited) {
        $testProcess.Kill()
        $testProcess.WaitForExit()
    }
    [Environment]::SetEnvironmentVariable('BLITZDX_RENDERER',$previousRenderer,'Process')
    Remove-Item -LiteralPath $stagePaths -Force -ErrorAction SilentlyContinue
    Pop-Location
}
