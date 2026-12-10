$ErrorActionPreference = 'Stop'

$root = (Get-Location).Path
if (-not (Test-Path (Join-Path $root 'blitz3dx.sln')) -and
    -not (Test-Path (Join-Path $root 'blitzdx.sln'))) {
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

function Replace-Once([string]$text, [string]$old, [string]$replacement, [string]$label) {
    $count = ([regex]::Matches($text, [regex]::Escape($old))).Count
    if ($count -ne 1) { throw "Expected exactly one match for '$label'; found $count. No files have been changed." }
    return $text.Replace($old, $replacement)
}

$paths = @(
    'gxruntime\std.h',
    'gxruntime\gxaudio.h',
    'gxruntime\gxsound.h',
    'gxruntime\gxruntime.cpp',
    'gxruntime\gxaudio.cpp',
    'gxruntime\gxsound.cpp'
)
$original = @{}
foreach ($path in $paths) { $original[$path] = Read-Source $path }

# Preflight all source changes in memory. Nothing is written until every anchor matches.
$changed = @{}

$text = $original['gxruntime\std.h']
$nl = Get-Newline $text
$old = '#include "..//fmod375/include/fmod.h"'
$new = '#if defined(_WIN64)' + $nl +
       '#include "../fmod375/x64/inc/fmod.h"' + $nl +
       '#else' + $nl +
       '#include "..//fmod375/include/fmod.h"' + $nl +
       '#endif'
$changed['gxruntime\std.h'] = Replace-Once $text $old $new 'FMOD header selection in std.h'

$text = $original['gxruntime\gxsound.h']
$nl = Get-Newline $text
$old = 'struct FSOUND_SAMPLE;'
$new = '#if defined(_WIN64)' + $nl +
       'struct FMOD_SOUND;' + $nl +
       'typedef FMOD_SOUND gxAudioSample;' + $nl +
       '#else' + $nl +
       'struct FSOUND_SAMPLE;' + $nl +
       'typedef FSOUND_SAMPLE gxAudioSample;' + $nl +
       '#endif'
$text = Replace-Once $text $old $new 'sample type forward declaration in gxsound.h'
$text = Replace-Once $text 'gxSound( gxAudio *audio,FSOUND_SAMPLE *sample );' 'gxSound( gxAudio *audio,gxAudioSample *sample );' 'gxSound constructor sample type'
$text = Replace-Once $text 'int def_freq,def_vol,def_pan,def_pri;' ('#if defined(_WIN64)' + $nl +
    '    float def_freq,def_vol,def_pan;' + $nl +
    '    int def_pri;' + $nl +
    '#else' + $nl +
    '    int def_freq,def_vol,def_pan,def_pri;' + $nl +
    '#endif') 'architecture-specific sound defaults'
$text = Replace-Once $text 'FSOUND_SAMPLE *sample;' 'gxAudioSample *sample;' 'gxSound sample member'
$changed['gxruntime\gxsound.h'] = $text

$text = $original['gxruntime\gxaudio.h']
$nl = Get-Newline $text
$text = Replace-Once $text 'struct FSOUND_SAMPLE;' ('#if defined(_WIN64)' + $nl +
    'struct FMOD_SYSTEM;' + $nl +
    '#endif') 'FMOD system forward declaration in gxaudio.h'
$text = Replace-Once $text 'gxChannel *play( FSOUND_SAMPLE *sample );' 'gxChannel *play( gxAudioSample *sample );' 'gxAudio play sample type'
$text = Replace-Once $text 'gxChannel *play3d( FSOUND_SAMPLE *sample,const float pos[3],const float vel[3] );' 'gxChannel *play3d( gxAudioSample *sample,const float pos[3],const float vel[3] );' 'gxAudio play3d sample type'
$text = Replace-Once $text 'gxAudio( gxRuntime *runtime );' ('gxAudio( gxRuntime *runtime );' + $nl +
    '#if defined(_WIN64)' + $nl +
    '    bool isInitialized() const;' + $nl +
    '#endif') 'x64 audio initialization query'
$text = Replace-Once $text 'private:' ('private:' + $nl +
    '#if defined(_WIN64)' + $nl +
    '    FMOD_SYSTEM *system;' + $nl +
    '#endif') 'FMOD system member in gxaudio.h'
$changed['gxruntime\gxaudio.h'] = $text

$text = $original['gxruntime\gxruntime.cpp']
$nl = Get-Newline $text
$new = @'
gxAudio *gxRuntime::openAudio( int flags ){
#if defined(_WIN64)
	if( audio ) return 0;
	audio=d_new gxAudio( this );
	if( !audio->isInitialized() ){
		delete audio;
		audio=0;
		return 0;
	}
#else
	if( audio ) return 0;
	int f_flags=
		FSOUND_INIT_GLOBALFOCUS|
		FSOUND_INIT_USEDEFAULTMIDISYNTH;

	FSOUND_SetHWND( hwnd );
	if( !FSOUND_Init( 44100,1024,f_flags ) ){
		return 0;
	}

	audio=d_new gxAudio( this );
#endif
	return audio;
}
'@
$new = $new.Replace("`n", $nl)

# Match the openAudio function by its signature and the following closeAudio function,
# not by indentation or line endings. This tolerates tabs, spaces, and blank-line changes.
$pattern = '(?ms)^gxAudio\s*\*\s*gxRuntime::openAudio\s*\(\s*int\s+flags\s*\)\s*\{.*?^[ \t]*\}\r?\n(?=[ \t\r\n]*void\s+gxRuntime::closeAudio\s*\()'
$functionMatches = [regex]::Matches($text, $pattern)
if ($functionMatches.Count -ne 1) {
    throw "Expected exactly one gxRuntime::openAudio function before gxRuntime::closeAudio; found $($functionMatches.Count). No files have been changed."
}
$match = $functionMatches[0]
$text = $text.Substring(0, $match.Index) + $new + $nl + $nl + $text.Substring($match.Index + $match.Length)
$changed['gxruntime\gxruntime.cpp'] = $text

foreach ($path in @('gxruntime\gxaudio.cpp', 'gxruntime\gxsound.cpp')) {
    $text = $original[$path]
    if ($text.Contains('gxaudio_fmod2.inl') -or $text.Contains('gxsound_fmod2.inl')) {
        throw "$path already appears to contain an FMOD 2 backend wrapper. No files have been changed."
    }
    $nl = Get-Newline $text
    $include = if ($path.EndsWith('gxaudio.cpp')) { 'gxaudio_fmod2.inl' } else { 'gxsound_fmod2.inl' }
    $changed[$path] = '#if defined(_WIN64)' + $nl + '#include "' + $include + '"' + $nl + '#else' + $nl + $text + $nl + '#endif // _WIN64' + $nl
}

# Refuse to overwrite backend files if a prior partial attempt exists.
$newFiles = @{
    'gxruntime\gxaudio_fmod2.inl' = $(Join-Path $PSScriptRoot 'gxaudio_fmod2.inl')
    'gxruntime\gxsound_fmod2.inl' = $(Join-Path $PSScriptRoot 'gxsound_fmod2.inl')
}
foreach ($relative in $newFiles.Keys) {
    if (Test-Path (Join-Path $root $relative)) { throw "Refusing to overwrite existing file: $relative" }
    if (-not (Test-Path $newFiles[$relative])) { throw "Bundled backend source is missing: $($newFiles[$relative])" }
}

# Back up all modified files outside the repository, retaining relative paths.
$backupRoot = Join-Path $env:LOCALAPPDATA ('Temp\BlitzDX-FMOD2-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Path $backupRoot -Force | Out-Null
foreach ($path in $paths) {
    $backup = Join-Path $backupRoot $path
    New-Item -ItemType Directory -Path (Split-Path $backup -Parent) -Force | Out-Null
    [System.IO.File]::Copy((Join-Path $root $path), $backup, $true)
}

try {
    foreach ($path in $paths) {
        [System.IO.File]::WriteAllText((Join-Path $root $path), $changed[$path])
    }
    foreach ($relative in $newFiles.Keys) {
        $destination = Join-Path $root $relative
        [System.IO.File]::Copy($newFiles[$relative], $destination, $false)
    }
}
catch {
    foreach ($path in $paths) {
        $backup = Join-Path $backupRoot $path
        if (Test-Path $backup) { [System.IO.File]::Copy($backup, (Join-Path $root $path), $true) }
    }
    foreach ($relative in $newFiles.Keys) {
        $destination = Join-Path $root $relative
        if (Test-Path $destination) { Remove-Item $destination -Force }
    }
    throw
}

Write-Host 'FMOD Core 2.04 x64 backend changes applied.' -ForegroundColor Green
Write-Host 'Modified: std.h, gxaudio.h, gxsound.h, gxruntime.cpp, gxaudio.cpp, gxsound.cpp'
Write-Host 'Added: gxaudio_fmod2.inl, gxsound_fmod2.inl'
Write-Host "Backups: $backupRoot"
Write-Host 'Win32 retains the original FMOD 3.75 source path.'
Write-Host 'CD-track playback is not implemented in the FMOD Core 2.04 backend; playCDTrack returns null.'
Write-Host 'The x64 FMOD import library is linked using the pragma in gxaudio_fmod2.inl.'
