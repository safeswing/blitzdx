$ErrorActionPreference = 'Stop'

$root = (Get-Location).Path
if (-not (Test-Path (Join-Path $root 'blitz3dx.sln'))) {
    throw 'Run this script from the BlitzDX repository root (the folder containing blitz3dx.sln).'
}

function Read-Source([string]$relativePath) {
    $fullPath = Join-Path $root $relativePath
    if (-not (Test-Path $fullPath)) { throw "Required file not found: $relativePath" }
    return [System.IO.File]::ReadAllText($fullPath)
}

function Get-Newline([string]$text) {
    if ($text.Contains("`r`n")) { return "`r`n" }
    return "`n"
}

function Replace-Once([string]$text,[string]$old,[string]$replacement,[string]$label) {
    $count = ([regex]::Matches($text,[regex]::Escape($old))).Count
    if ($count -ne 1) { throw "Expected exactly one match for '$label'; found $count. No files have been changed." }
    return $text.Replace($old,$replacement)
}

function Replace-Count([string]$text,[string]$old,[string]$replacement,[int]$expected,[string]$label) {
    $count = ([regex]::Matches($text,[regex]::Escape($old))).Count
    if ($count -ne $expected) { throw "Expected $expected matches for '$label'; found $count. No files have been changed." }
    return $text.Replace($old,$replacement)
}

$packageRoot = Join-Path $root 'packages\Microsoft.DXSDK.D3DX.9.29.952.8'
$headerPath = Join-Path $packageRoot 'build\native\include\D3DX9Xof.h'
$libraryPath = Join-Path $packageRoot 'build\native\release\lib\x64\d3dx9.lib'
$runtimeDllPath = Join-Path $packageRoot 'build\native\release\bin\x64\D3DX9_43.dll'
if (-not (Test-Path $headerPath)) { throw "D3DX9 X-File header not found: $headerPath. Restore Microsoft.DXSDK.D3DX 9.29.952.8 first." }
if (-not (Test-Path $libraryPath)) { throw "x64 D3DX9 import library not found: $libraryPath. Check the restored NuGet package layout." }
if (-not (Test-Path $runtimeDllPath)) { throw "x64 D3DX9 runtime DLL not found: $runtimeDllPath." }

$ttfPath = Join-Path $root '_release\cfg\cascadia.code-pl.ttf'
if (-not (Test-Path $ttfPath)) {
    Write-Warning "Cascadia Code PL was not found at $ttfPath. The IDE changes will still apply, but the editor will fall back to its previous font until this TTF is placed there."
}

$paths = @(
    'blitz3d\loader_x.cpp',
    'blitz3d\blitz3d.vcxproj',
    'bbruntime_dll\bbruntime_dll.vcxproj',
    'blitzide\prefs.h',
    'blitzide\prefs.cpp'
)
$original = @{}
foreach ($path in $paths) { $original[$path] = Read-Source $path }
$changed = @{}

# Preserve the complete legacy loader in the Win32 branch; the x64 branch
# includes the new D3DX9 ID3DXFile implementation.
$text = $original['blitz3d\loader_x.cpp']
$nl = Get-Newline $text
$text = Replace-Once $text '#include <d3d.h> // D3DMATRIX used by the legacy .X animation importer.' '' 'move legacy D3D header into Win32 branch'
$old = @'
#include "minidx9/include/dxfile.h"
#include "minidx9/include/rmxfguid.h"
#include "minidx9/include/rmxftmpl.h"
'@
$new = @'
#if defined(_WIN64)
#include <D3DX9Xof.h>
#include "minidx9/include/rmxfguid.h"
#include "minidx9/include/rmxftmpl.h"
#include "loader_x_x64.inl"
#else
#include <d3d.h> // D3DMATRIX used by the legacy Win32 .X importer.
#include "minidx9/include/dxfile.h"
#include "minidx9/include/rmxfguid.h"
#include "minidx9/include/rmxftmpl.h"
'@
$old = $old.TrimStart("`r","`n").Replace("`n",$nl)
$new = $new.TrimStart("`r","`n").Replace("`n",$nl)
$text = Replace-Once $text $old $new 'legacy loader include block'
$text = $text.TrimEnd("`r","`n") + $nl + '#endif // _WIN64' + $nl
$changed['blitz3d\loader_x.cpp'] = $text

# Make the NuGet D3DX9 headers visible to the x64 compile configurations.
$text = $original['blitz3d\blitz3d.vcxproj']
$old = '..\freetype\include;%(AdditionalIncludeDirectories)'
$new = '..\freetype\include;..\packages\Microsoft.DXSDK.D3DX.9.29.952.8\build\native\include;%(AdditionalIncludeDirectories)'
$changed['blitz3d\blitz3d.vcxproj'] = Replace-Count $text $old $new 2 'x64 D3DX9 include directories'

# Keep d3dxof.lib for Win32 only; x64 links D3dx9.lib and deploys D3DX9_43.dll.
$text = $original['bbruntime_dll\bbruntime_dll.vcxproj']
$old = '<Library Include="..\blitz3d\minidx9\lib\d3dxof.lib" />'
$new = '<Library Include="..\blitz3d\minidx9\lib\d3dxof.lib" Condition="''$(Platform)''!=''x64''" />' + (Get-Newline $text) + '    <Library Include="..\packages\Microsoft.DXSDK.D3DX.9.29.952.8\build\native\release\lib\x64\d3dx9.lib" Condition="''$(Platform)''==''x64''" />'
$changed['bbruntime_dll\bbruntime_dll.vcxproj'] = Replace-Once $text $old $new 'architecture-specific X-File import libraries'

$text = $changed['bbruntime_dll\bbruntime_dll.vcxproj']
$nl = Get-Newline $text
$old = 'copy /Y "$(BlitzDXFMODCoreX64RuntimeDLL)" "$(OutDir)"'
$new = $old + $nl + 'copy /Y "..\packages\Microsoft.DXSDK.D3DX.9.29.952.8\build\native\release\bin\x64\D3DX9_43.dll" "$(OutDir)D3DX9_43.dll"'
$changed['bbruntime_dll\bbruntime_dll.vcxproj'] = Replace-Once $text $old $new 'x64 D3DX9 runtime deployment'

# Track the process-private Cascadia font only for the IDE editor control.
$text = $original['blitzide\prefs.h']
$old = @'
private:

	void setDefault();
	void createFonts();
'@
$new = @'
private:

	bool editorFontResourceLoaded;
	string editorFontResourcePath;
	void setDefault();
	void createFonts();
'@
$old = $old.TrimStart("`r","`n").Replace("`n",(Get-Newline $text))
$new = $new.TrimStart("`r","`n").Replace("`n",(Get-Newline $text))
$changed['blitzide\prefs.h'] = Replace-Once $text $old $new 'private editor font state'

$text = $original['blitzide\prefs.cpp']
$nl = Get-Newline $text
$text = Replace-Once $text 'homeDir=p;' ('homeDir=p;' + $nl + $nl +
    '    editorFontResourcePath=homeDir+"/cfg/cascadia.code-pl.ttf";' + $nl +
    '    editorFontResourceLoaded=(AddFontResourceExA(editorFontResourcePath.c_str(),FR_PRIVATE,0)!=0);') 'private Cascadia Code PL font registration'
$text = Replace-Once $text 'font_editor=s;font_editor_height=h;' ('font_editor=s;' + $nl +
    '                if(font_editor=="blitz" && editorFontResourceLoaded) font_editor="CascadiaCodePL";' + $nl +
    '                font_editor_height=h;') 'legacy editor font preference migration'
$old = @'
	if( !rendererExplicit || (renderer!="directx7" && renderer!="directx12") )
		renderer="directx12";
	createFonts();
'@
$new = @'
	if( !rendererExplicit || (renderer!="directx7" && renderer!="directx12") )
		renderer="directx12";
	if(font_editor=="CascadiaCodePL" && !editorFontResourceLoaded) font_editor="blitz";
	createFonts();
'@
$old = $old.TrimStart("`r","`n").Replace("`n",$nl)
$new = $new.TrimStart("`r","`n").Replace("`n",$nl)
$text = Replace-Once $text $old $new 'missing-font fallback after preferences'

$old = @'
#ifdef PLUS
	font_editor="courier";
	font_editor_height=10;
#else
	font_editor="blitz";
	font_editor_height=12;
#endif
	font_tabs="verdana";
'@
$new = @'
#ifdef PLUS
	font_editor="courier";
	font_editor_height=10;
#else
	font_editor="blitz";
	font_editor_height=12;
#endif
	if(editorFontResourceLoaded) font_editor="CascadiaCodePL";
	font_tabs="verdana";
'@
$old = $old.TrimStart("`r","`n").Replace("`n",$nl)
$new = $new.TrimStart("`r","`n").Replace("`n",$nl)
$text = Replace-Once $text $old $new 'Cascadia Code PL default editor font'

$text = Replace-Once $text 'void Prefs::close(){' ('void Prefs::close(){' + $nl + $nl +
    '    if(editorFontResourceLoaded){' + $nl +
    '        editFont.DeleteObject();' + $nl +
    '        RemoveFontResourceExA(editorFontResourcePath.c_str(),FR_PRIVATE,0);' + $nl +
    '        editorFontResourceLoaded=false;' + $nl +
    '    }') 'private editor font cleanup'

$text = Replace-Once $text 'editFont.CreatePointFont( font_editor_height*10,font_editor.c_str() );' ('string editorFace=font_editor;' + $nl +
    '    if(editorFace=="CascadiaCodePL") editorFace="Cascadia Code PL";' + $nl +
    '    editFont.CreatePointFont( font_editor_height*10,editorFace.c_str() );') 'Cascadia font face mapping'
$changed['blitzide\prefs.cpp'] = $text

# Validate the new backend is present and will not overwrite an existing file.
$backendSource = Join-Path $PSScriptRoot 'loader_x_x64.inl'
if (-not (Test-Path $backendSource)) { throw "Bundled x64 loader source is missing: $backendSource" }
$backendDestination = Join-Path $root 'blitz3d\loader_x_x64.inl'
if (Test-Path $backendDestination) { throw 'blitz3d\loader_x_x64.inl already exists. Inspect the existing file before applying this patch.' }

# Preflight the backup destination and copy every original before writing.
$backupRoot = Join-Path $env:LOCALAPPDATA ('Temp\BlitzDX-X64.9-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Path $backupRoot -Force | Out-Null
foreach ($path in $paths) {
    $backup = Join-Path $backupRoot $path
    New-Item -ItemType Directory -Path (Split-Path $backup -Parent) -Force | Out-Null
    [System.IO.File]::Copy((Join-Path $root $path),$backup,$true)
}

$utf8NoBom = New-Object -TypeName System.Text.UTF8Encoding -ArgumentList $false
try {
    foreach ($path in $paths) {
        [System.IO.File]::WriteAllText((Join-Path $root $path),$changed[$path],$utf8NoBom)
    }
    [System.IO.File]::Copy($backendSource,$backendDestination,$false)
}
catch {
    foreach ($path in $paths) {
        $backup = Join-Path $backupRoot $path
        if (Test-Path $backup) { [System.IO.File]::Copy($backup,(Join-Path $root $path),$true) }
    }
    if (Test-Path $backendDestination) { Remove-Item $backendDestination -Force }
    throw
}

Write-Host 'X64.9 source migration applied.' -ForegroundColor Green
Write-Host 'Modified: loader_x.cpp, blitz3d.vcxproj, bbruntime_dll.vcxproj, prefs.h, prefs.cpp'
Write-Host 'Added: blitz3d\loader_x_x64.inl'
Write-Host 'Win32 retains the original DirectXFile loader and d3dxof.lib.'
Write-Host 'x64 uses ID3DXFile via D3DX9Xof.h / D3dx9.lib and deploys D3DX9_43.dll.'
Write-Host 'The IDE editor uses Cascadia Code PL when the private TTF is available; Blitz.fon and syntax formatting are unchanged.'
Write-Host "Backups: $backupRoot"
Write-Host 'The patch has not been compiled with MSVC. Build Release x64 and test static, textured, hierarchical, and animated .X assets before treating the migration as complete.'
