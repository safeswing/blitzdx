$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$binDir = Join-Path $repoRoot '_release\bin'
$x64Dir = Join-Path $binDir 'x64'
$compiler = Join-Path $x64Dir 'blitzcc.exe'

if (-not (Test-Path -LiteralPath $compiler -PathType Leaf)) {
    throw "x64 BlitzCC not found: $compiler"
}
foreach ($name in @('linker.dll','runtime.dll','FreeImage.dll','fmod.dll','D3DX9_43.dll')) {
    if (-not (Test-Path -LiteralPath (Join-Path $x64Dir $name) -PathType Leaf)) {
        throw "Required x64 runtime dependency missing: $(Join-Path $x64Dir $name)"
    }
}

$cases = @(
    'X64.19-IO-01-Before-DX12',
    'X64.19-IO-02-After-DX12-Init',
    'X64.19-IO-03-After-Scene-Setup',
    'X64.19-IO-04-After-DX12-Flip'
)
$previousRenderer = [Environment]::GetEnvironmentVariable('BLITZDX_RENDERER','Process')
$results = @()

Push-Location $binDir
try {
    [Environment]::SetEnvironmentVariable('BLITZDX_RENDERER','directx12','Process')

    foreach ($case in $cases) {
        $source = Join-Path $PSScriptRoot ($case + '.bb')
        $output = Join-Path $x64Dir ($case + '.exe')
        if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
            throw "Isolation source missing: $source"
        }

        Write-Host "`n=== $case ===" -ForegroundColor Cyan
        Write-Host "Compiling: $source"
        & $compiler -o $output $source
        $compileCode = $LASTEXITCODE
        if ($compileCode -ne 0) {
            $results += [pscustomobject]@{ Test=$case; Result='COMPILE FAILED'; ExitCode=$compileCode }
            Write-Warning "Compiler exited with $compileCode; continuing with next case."
            continue
        }

        $ioPath = Join-Path $binDir ($case + '.txt')
        Remove-Item -LiteralPath $ioPath -Force -ErrorAction SilentlyContinue
        Write-Host 'Launching test. A successful test displays its checkpoints and exits automatically.' -ForegroundColor Yellow
        & $output
        $runCode = $LASTEXITCODE
        $fileState = 'NO OUTPUT FILE'
        if (Test-Path -LiteralPath $ioPath -PathType Leaf) {
            $contents = Get-Content -LiteralPath $ioPath -Raw -ErrorAction SilentlyContinue
            if ($contents -match 'BlitzDX X64.19 IO isolation completed') {
                $fileState = 'FILE CONTENT VERIFIED'
            } else {
                $fileState = 'FILE EXISTS, CONTENT INCOMPLETE'
            }
        }
        if ($runCode -eq 0 -and $fileState -eq 'FILE CONTENT VERIFIED') {
            $result = 'PASS'
            Write-Host "PASS: $case returned and wrote the expected file." -ForegroundColor Green
        } elseif ($runCode -ne 0) {
            $result = 'CRASH / ABNORMAL EXIT'
            $unsigned = [BitConverter]::ToUInt32([BitConverter]::GetBytes([int]$runCode),0)
            Write-Warning ("$case exited with {0} (0x{1:X8}); {2}." -f $runCode,$unsigned,$fileState)
        } else {
            $result = $fileState
            Write-Warning "$case exited normally but did not produce the expected file contents: $fileState"
        }
        $results += [pscustomobject]@{ Test=$case; Result=$result; ExitCode=$runCode; File=$fileState }
        Remove-Item -LiteralPath $ioPath -Force -ErrorAction SilentlyContinue
    }

    Write-Host "`n=== X64.19 FILESYSTEM ISOLATION RESULTS ===" -ForegroundColor Cyan
    $results | Format-Table -AutoSize
    Write-Host 'Interpretation:' -ForegroundColor Yellow
    Write-Host '  Case 01 fails: WriteFile path fails without DX12; focus on native file stream/runtime ABI.'
    Write-Host '  Case 01 passes, Case 02 fails: failure appears after Graphics3D/DX12 initialization.'
    Write-Host '  Case 02 passes, Case 03 fails: focus on scene/camera/cube setup side effects.'
    Write-Host '  Case 03 passes, Case 04 fails: focus on DX12 Flip/presentation side effects.'
    Write-Host '  All pass: the original integration sequence has another interaction or cleanup issue.'
}
finally {
    [Environment]::SetEnvironmentVariable('BLITZDX_RENDERER',$previousRenderer,'Process')
    Pop-Location
}
