$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$binDir = Join-Path $repoRoot '_release\bin'
$x64Dir = Join-Path $binDir 'x64'
$compiler = Join-Path $x64Dir 'blitzcc.exe'
$source = Join-Path $PSScriptRoot 'X64.28-Runtime-Subsystems.bb'
$output = Join-Path $x64Dir 'X64.28-Runtime-Subsystems.exe'
$dataPath = Join-Path $binDir 'X64.28-Runtime-Subsystems.bin'
$assetSource = Join-Path (Join-Path $PSScriptRoot 'assets') 'X64.19-Silent.wav'
$assetPath = Join-Path $binDir 'X64.28-Silent.wav'
$testDir = Join-Path $binDir 'X64.28-FS'

foreach ($path in @($compiler,(Join-Path $x64Dir 'linker.dll'),(Join-Path $x64Dir 'runtime.dll'),$assetSource)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required x64 test file missing: $path" }
}
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Test source missing: $source" }
foreach ($path in @($dataPath,$assetPath,$testDir)) {
    if (Test-Path -LiteralPath $path) { throw "Refusing to overwrite existing test data: $path" }
}

Push-Location $binDir
try {
    Copy-Item -LiteralPath $assetSource -Destination $assetPath
    Write-Host 'Building the x64 runtime-subsystem smoke test...' -ForegroundColor Cyan
    & $compiler -o $output $source
    if ($LASTEXITCODE -ne 0) { throw "BlitzCC compilation failed with exit code $LASTEXITCODE" }

    $process = Start-Process -FilePath $output -WorkingDirectory $binDir -PassThru -Wait
    if ($process.ExitCode -ne 0) { throw "Runtime-subsystem smoke test exited with $($process.ExitCode)" }
    if (-not (Test-Path -LiteralPath $dataPath -PathType Leaf)) { throw 'Runtime-subsystem result was not created.' }

    $bytes = [IO.File]::ReadAllBytes($dataPath)
    if ($bytes.Length -ne 24) { throw "Expected six 32-bit subsystem results, found $($bytes.Length) bytes; partial data: $([BitConverter]::ToString($bytes))." }
    $results = @()
    for ($i=0; $i -lt 6; ++$i) { $results += [BitConverter]::ToInt32($bytes,$i*4) }
    $names = @('Strings','Banks','Data/Restore','Filesystem/Directory','Audio (optional)','Input')
    for ($i=0; $i -lt 4; ++$i) {
        if ($results[$i] -ne 1) { throw "$($names[$i]) subsystem check failed (value $($results[$i]))." }
    }
    if ($results[4] -notin @(0,1)) { throw "Invalid optional audio status: $($results[4])." }
    if ($results[5] -ne 1) { throw "Input subsystem check failed (value $($results[5]))." }
    Write-Host "PASS: strings, unaligned banks, DATA/RESTORE, filesystem/directory, and input. Audio status: $($results[4]) (0 means unavailable and skipped)." -ForegroundColor Green
}
finally {
    Remove-Item -LiteralPath $dataPath -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $assetPath -Force -ErrorAction SilentlyContinue
    if (Test-Path -LiteralPath $testDir -PathType Container) { Remove-Item -LiteralPath $testDir -Recurse -Force -ErrorAction SilentlyContinue }
    Pop-Location
}
