; BlitzDX X64.28 - runtime subsystem and pointer-width integration test

Data 28,1.5,"first data item"
.X64_28_RestorePoint
Data "restored data item",31

X64_28_Stream%=WriteFile("X64.28-Runtime-Subsystems.bin")
If X64_28_Stream%=0 Then End

; Strings: replacement, empty-pattern handling, case conversion, trim, and UTF-8 length.
X64_28_Text$=Trim$("  BlitzDX ABI  ")
X64_28_Text$=Replace$(X64_28_Text$,"ABI","x64")
X64_28_Text$=Upper$(X64_28_Text$)
X64_28_Text$=Lower$(X64_28_Text$)
X64_28_StringsOK%=0
If X64_28_Text$="blitzdx x64" And Replace$("abc","","x")="abc" And Len("runtime")=7 Then X64_28_StringsOK%=1
WriteInt(X64_28_Stream%,X64_28_StringsOK%)

; Memory banks: exercise unaligned byte/short/int/float accesses and copying.
X64_28_Bank%=CreateBank(16)
X64_28_Copy%=CreateBank(16)
X64_28_BankOK%=0
If X64_28_Bank%<>0 And X64_28_Copy%<>0 Then
	PokeByte(X64_28_Bank%,0,171)
	PokeShort(X64_28_Bank%,1,4660)
	PokeInt(X64_28_Bank%,3,305419896)
	PokeFloat(X64_28_Bank%,7,2.5)
	ResizeBank(X64_28_Bank%,24)
	PokeInt(X64_28_Bank%,20,99)
	CopyBank(X64_28_Bank%,0,X64_28_Copy%,0,24)
	If PeekByte(X64_28_Copy%,0)=171 And PeekShort(X64_28_Copy%,1)=4660 And PeekInt(X64_28_Copy%,3)=305419896 And PeekFloat(X64_28_Copy%,7)>2.49 And PeekFloat(X64_28_Copy%,7)<2.51 And PeekInt(X64_28_Copy%,20)=99 And BankSize(X64_28_Bank%)=24 Then X64_28_BankOK%=1
EndIf
If X64_28_Bank%<>0 Then FreeBank(X64_28_Bank%)
If X64_28_Copy%<>0 Then FreeBank(X64_28_Copy%)
WriteInt(X64_28_Stream%,X64_28_BankOK%)

; DATA records have fixed, aligned x64 slots; RESTORE must skip mixed types correctly.
Restore
Read X64_28_Int%
Read X64_28_Float#
Read X64_28_First$
Restore X64_28_RestorePoint
Read X64_28_Restored$
Read X64_28_RestoredInt%
X64_28_DataOK%=0
If X64_28_Int%=28 And X64_28_Float#>1.49 And X64_28_Float#<1.51 And X64_28_First$="first data item" And X64_28_Restored$="restored data item" And X64_28_RestoredInt%=31 Then X64_28_DataOK%=1
WriteInt(X64_28_Stream%,X64_28_DataOK%)

; Filesystem and directory iteration.
X64_28_FilesOK%=0
CreateDir("X64.28-FS")
X64_28_File%=WriteFile("X64.28-FS\source.txt")
If X64_28_File%<>0 Then
	WriteLine(X64_28_File%,"filesystem round trip")
	CloseFile(X64_28_File%)
	CopyFile("X64.28-FS\source.txt","X64.28-FS\copy.txt")
	X64_28_Dir%=ReadDir("X64.28-FS")
	X64_28_Found%=0
	If X64_28_Dir%<>0 Then
		For X64_28_Index%=0 To 15
			X64_28_Name$=NextFile(X64_28_Dir%)
			If X64_28_Name$="source.txt" Then X64_28_Found%=X64_28_Found%+1
			If X64_28_Name$="copy.txt" Then X64_28_Found%=X64_28_Found%+1
		Next
		CloseDir(X64_28_Dir%)
	EndIf
	X64_28_Read%=ReadFile("X64.28-FS\source.txt")
	X64_28_Readback$=""
	If X64_28_Read%<>0 Then
		X64_28_Readback$=ReadLine(X64_28_Read%)
		CloseFile(X64_28_Read%)
	EndIf
	X64_28_CurrentDir%=ReadDir("")
	X64_28_CurrentDirOK%=0
	If X64_28_CurrentDir%<>0 Then
		X64_28_CurrentDirOK%=1
		CloseDir(X64_28_CurrentDir%)
	EndIf
	If FileType("X64.28-FS\source.txt")=1 And FileType("X64.28-FS\copy.txt")=1 And FileSize("X64.28-FS\source.txt")>0 And FileExtension$("X64.28-FS\source.txt")="txt" And X64_28_Readback$="filesystem round trip" And X64_28_Found%=2 And X64_28_CurrentDirOK%=1 Then X64_28_FilesOK%=1
	DeleteFile("X64.28-FS\copy.txt")
	DeleteFile("X64.28-FS\source.txt")
EndIf
DeleteDir("X64.28-FS")
WriteInt(X64_28_Stream%,X64_28_FilesOK%)

; Audio is optional on machines without a usable output device; exercise the API either way.
X64_28_AudioStatus%=0
X64_28_Sound%=LoadSound("X64.28-Silent.wav")
If X64_28_Sound%<>0 Then
	X64_28_AudioStatus%=1
	FreeSound(X64_28_Sound%)
EndIf
WriteInt(X64_28_Stream%,X64_28_AudioStatus%)

; Input functions are nonblocking and valid in the headless smoke test.
X64_28_AppDir$=SystemProperty$("appdir")
X64_28_Key%=KeyDown(1)
X64_28_MouseX%=MouseX()
X64_28_MouseY%=MouseY()
X64_28_InputOK%=0
If Len(X64_28_AppDir$)>0 Then X64_28_InputOK%=1

WriteInt(X64_28_Stream%,X64_28_InputOK%)
CloseFile(X64_28_Stream%)
End
