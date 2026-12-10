$ErrorActionPreference = 'Stop'

$root = (Get-Location).Path
if (-not (Test-Path (Join-Path $root 'blitz3dx.sln'))) {
    throw 'Run this script from the BlitzDX repository root (the folder containing blitz3dx.sln).'
}

$relativePath = 'blitz3d\loader_x.cpp'
$sourcePath = Join-Path $root $relativePath
if (-not (Test-Path $sourcePath)) { throw "Required source file not found: $relativePath" }

$text = [System.IO.File]::ReadAllText($sourcePath)
$newline = if ($text.Contains("`r`n")) { "`r`n" } else { "`n" }
$target = '#include <D3DX9Xof.h>'
$targetCount = ([regex]::Matches($text, [regex]::Escape($target))).Count
if ($targetCount -ne 1) {
    throw "Expected exactly one $target include; found $targetCount. No files have been changed."
}

$targetIndex = $text.IndexOf($target, [System.StringComparison]::Ordinal)
$d3d9Include = '#include <d3d9.h>'
$d3d9BeforeCount = ([regex]::Matches($text.Substring(0, $targetIndex), [regex]::Escape($d3d9Include))).Count
$d3d9TotalCount = ([regex]::Matches($text, [regex]::Escape($d3d9Include))).Count

if ($d3d9BeforeCount -gt 0) {
    Write-Host 'D3D9 header already precedes D3DX9Xof.h. No changes needed.' -ForegroundColor Green
    exit 0
}
if ($d3d9TotalCount -gt 0) {
    throw 'A d3d9.h include already exists after D3DX9Xof.h. Inspect loader_x.cpp manually; no files have been changed.'
}

$replacement = '#include <d3d9.h> // Supplies Direct3D 9 types required by D3DX9Xof.h.' + $newline + $target
$updated = $text.Replace($target, $replacement)
if ($updated -eq $text) { throw 'The source replacement produced no change. No files have been changed.' }

$backupRoot = Join-Path $env:LOCALAPPDATA ('Temp\BlitzDX-X64.9.1-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Path $backupRoot -Force | Out-Null
$backupPath = Join-Path $backupRoot $relativePath
New-Item -ItemType Directory -Path (Split-Path $backupPath -Parent) -Force | Out-Null
[System.IO.File]::Copy($sourcePath, $backupPath, $false)

$utf8NoBom = New-Object -TypeName System.Text.UTF8Encoding -ArgumentList $false
try {
    [System.IO.File]::WriteAllText($sourcePath, $updated, $utf8NoBom)
}
catch {
    [System.IO.File]::Copy($backupPath, $sourcePath, $true)
    throw
}

Write-Host 'X64.9.1 D3D9 include-order fix applied.' -ForegroundColor Green
Write-Host 'Modified: blitz3d\loader_x.cpp'
Write-Host 'The x64 branch now includes d3d9.h before D3DX9Xof.h.'
Write-Host 'No other source files or project settings were changed.'
Write-Host "Backup: $backupPath"
