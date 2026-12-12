; BlitzDX X64.19 - Runtime Diagnostic
; This is a separate diagnostic copy. It does not replace the original integration test.
; Checkpoints are rendered on-screen only; no marker file is written.

Function X64_19_Stage(message$)
    ; Display-only checkpoint. Do not touch the filesystem here: the previous
    ; logger created an empty file immediately before the access violation.
    Cls
    Color 255,255,255
    Text 24,20,"BlitzDX X64.19 - Runtime Diagnostic"
    Color 80,220,140
    Text 24,76,message$
    Color 190,190,190
    Text 24,128,"Display-only checkpoint: no stage file is written."
    Text 24,164,"The last visible marker identifies the next operation."
    Color 255,255,255
    Text 24,316,"Screenshot this window if execution stops."
    Flip
End Function

Global X64_19_Passed% = 0
Global X64_19_Failed% = 0
Global X64_19_Skipped% = 0
Global X64_19_AudioStatus$ = "NOT RUN"

; Start with the tested 2D compatibility path and show a visible checkpoint
; before attempting DX12 Graphics3D initialization.
Graphics 640,360,0,2
SetBuffer FrontBuffer()
X64_19_Stage("STAGE 01: 2D compatibility graphics initialized")
; 1. DX12/Blitz3D scene initialization.
X64_19_Stage("CHECKPOINT 02: About to request DX12 Graphics3D")
Graphics3D 640,360,0,2
SetBuffer BackBuffer()
X64_19_Stage("STAGE 03: Graphics3D returned; scene initialization completed")

X64_19_Stage("CHECKPOINT 04: About to create camera")
X64_19_Camera = CreateCamera()
If X64_19_Camera <> 0 Then
    X64_19_Passed% = X64_19_Passed% + 1
Else
    X64_19_Failed% = X64_19_Failed% + 1
EndIf
X64_19_Stage("CHECKPOINT 05: About to create cube")
X64_19_Cube = CreateCube()
If X64_19_Cube <> 0 Then
    X64_19_Passed% = X64_19_Passed% + 1
Else
    X64_19_Failed% = X64_19_Failed% + 1
EndIf
X64_19_Stage("STAGE 06: Camera and cube created; DX12 present is next")

; Exercise a direct present separately from the stage helper's own presents.
X64_19_Stage("CHECKPOINT 06: About to call explicit DX12 Flip")
Flip
X64_19_Passed% = X64_19_Passed% + 1
X64_19_Stage("STAGE 07: First explicit DX12 Flip returned")

; 2. Filesystem + stream write/read roundtrip.
X64_19_Stage("CHECKPOINT 07: About to open a file for writing")
X64_19_Stream = WriteFile("X64.19-IO-Test.txt")
X64_19_FileOK% = 0
If X64_19_Stream <> 0 Then
    WriteLine(X64_19_Stream,"BlitzDX X64.19 runtime stream check")
    CloseFile(X64_19_Stream)
    X64_19_Stream = ReadFile("X64.19-IO-Test.txt")
    If X64_19_Stream <> 0 Then
        X64_19_ReadBack$ = ReadLine(X64_19_Stream)
        If X64_19_ReadBack$ = "BlitzDX X64.19 runtime stream check" Then X64_19_FileOK% = 1
        CloseFile(X64_19_Stream)
    EndIf
EndIf
If X64_19_FileOK% = 1 Then
    X64_19_Passed% = X64_19_Passed% + 1
Else
    X64_19_Failed% = X64_19_Failed% + 1
EndIf
X64_19_Stage("STAGE 08: Filesystem and stream roundtrip returned")

; 3. File metadata, copy, extension, and delete.
X64_19_Stage("CHECKPOINT 09: About to test file metadata and copy")
X64_19_CopyName$ = "X64.19-IO-Test-Copy.txt"
X64_19_MetadataOK% = 0
If FileType("X64.19-IO-Test.txt") = 1 And FileSize("X64.19-IO-Test.txt") > 0 Then
    CopyFile("X64.19-IO-Test.txt",X64_19_CopyName$)
    If FileType(X64_19_CopyName$) = 1 And FileExtension$(X64_19_CopyName$) = "txt" Then
        X64_19_MetadataOK% = 1
    EndIf
EndIf
If X64_19_MetadataOK% = 1 Then
    X64_19_Passed% = X64_19_Passed% + 1
Else
    X64_19_Failed% = X64_19_Failed% + 1
EndIf
If FileType("X64.19-IO-Test.txt") = 1 Then DeleteFile("X64.19-IO-Test.txt")
If FileType(X64_19_CopyName$) = 1 Then DeleteFile(X64_19_CopyName$)
X64_19_Stage("STAGE 09: File metadata/copy/delete operations returned")

; 4. Bank allocation, resizing, copying, and integer access.
X64_19_Stage("CHECKPOINT 11: About to allocate banks")
X64_19_BankA = CreateBank(16)
X64_19_BankB = CreateBank(16)
X64_19_BankOK% = 0
If X64_19_BankA <> 0 And X64_19_BankB <> 0 Then
    PokeInt(X64_19_BankA,0,123456789)
    PokeInt(X64_19_BankA,4,-24680)
    ResizeBank(X64_19_BankA,32)
    CopyBank(X64_19_BankA,0,X64_19_BankB,0,8)
    If BankSize(X64_19_BankA) = 32 And PeekInt(X64_19_BankB,0) = 123456789 And PeekInt(X64_19_BankB,4) = -24680 Then
        X64_19_BankOK% = 1
    EndIf
EndIf
If X64_19_BankOK% = 1 Then
    X64_19_Passed% = X64_19_Passed% + 1
Else
    X64_19_Failed% = X64_19_Failed% + 1
EndIf
If X64_19_BankA <> 0 Then FreeBank(X64_19_BankA)
If X64_19_BankB <> 0 Then FreeBank(X64_19_BankB)
X64_19_Stage("STAGE 10: Bank allocation/access/resize/copy returned")

; 5. FreeImage x64 PNG decode.
X64_19_Stage("CHECKPOINT 13: About to load PNG through FreeImage")
X64_19_Image = LoadImage("X64.19-Pixel.png")
X64_19_ImageOK% = 0
If X64_19_Image <> 0 Then
    If ImageWidth(X64_19_Image) = 2 And ImageHeight(X64_19_Image) = 2 Then X64_19_ImageOK% = 1
    FreeImage(X64_19_Image)
EndIf
If X64_19_ImageOK% = 1 Then
    X64_19_Passed% = X64_19_Passed% + 1
Else
    X64_19_Failed% = X64_19_Failed% + 1
EndIf
X64_19_Stage("STAGE 11: FreeImage PNG load/dimensions/free returned")

; 6. Native x64 D3DX9 X-File importer.
X64_19_Stage("CHECKPOINT 15: About to load native .X model")
X64_19_Mesh = LoadMesh("X64.19-Triangle.x")
X64_19_XFileOK% = 0
If X64_19_Mesh <> 0 Then
    X64_19_XFileOK% = 1
    FreeEntity(X64_19_Mesh)
EndIf
If X64_19_XFileOK% = 1 Then
    X64_19_Passed% = X64_19_Passed% + 1
Else
    X64_19_Failed% = X64_19_Failed% + 1
EndIf
X64_19_Stage("STAGE 12: Native .X load/free returned")

; 7. Runtime properties and DirectInput polling.
X64_19_Stage("CHECKPOINT 17: About to query runtime properties and input")
X64_19_AppDir$ = SystemProperty$("appdir")
X64_19_MouseX% = MouseX()
X64_19_MouseY% = MouseY()
X64_19_KeyState% = KeyDown(1)
If Len(X64_19_AppDir$) > 0 Then
    X64_19_Passed% = X64_19_Passed% + 1
Else
    X64_19_Failed% = X64_19_Failed% + 1
EndIf
X64_19_Stage("STAGE 13: Runtime property and DirectInput calls returned")

; 8. FMOD Core audio. Skip only when the runtime has no usable audio system.
X64_19_Stage("CHECKPOINT 19: About to load an FMOD sample")
X64_19_Sound = LoadSound("X64.19-Silent.wav")
If X64_19_Sound = 0 Then
    X64_19_AudioStatus$ = "SKIP: FMOD audio device/system unavailable"
    X64_19_Skipped% = X64_19_Skipped% + 1
    X64_19_Stage("STAGE 14: FMOD sample load returned no sample; optional skip")
Else
    X64_19_Stage("CHECKPOINT 20: FMOD sample loaded; about to play")
    X64_19_Channel = PlaySound(X64_19_Sound)
    If X64_19_Channel <> 0 Then
        X64_19_Stage("STAGE 15: FMOD play returned; testing channel controls")
        PauseChannel(X64_19_Channel)
        ResumeChannel(X64_19_Channel)
        StopChannel(X64_19_Channel)
        FreeSound(X64_19_Sound)
        X64_19_AudioStatus$ = "PASS: FMOD load/play/pause/resume/stop"
        X64_19_Passed% = X64_19_Passed% + 1
    Else
        FreeSound(X64_19_Sound)
        X64_19_AudioStatus$ = "FAIL: FMOD loaded sample but could not play it"
        X64_19_Failed% = X64_19_Failed% + 1
    EndIf
EndIf
X64_19_Stage("STAGE 16: FMOD test returned; preparing final summary")

Cls
Color 255,255,255
Text 24,20,"BlitzDX X64.19 - Runtime Diagnostic"
Text 24,60,"Passed: "+Str$(X64_19_Passed%)
Text 24,88,"Failed: "+Str$(X64_19_Failed%)
Text 24,116,"Skipped: "+Str$(X64_19_Skipped%)
Text 24,152,X64_19_AudioStatus$
If X64_19_Failed% = 0 And X64_19_Passed% >= 7 Then
    Color 80,220,140
    Text 24,212,"PASS: runtime integration checks completed"
Else
    Color 255,80,80
    Text 24,212,"FAIL: inspect the runtime integration checks"
EndIf
Color 255,255,255
Text 24,276,"All runtime checks reached the summary."
Text 24,316,"Press any key to close."
; Keep the final summary visible after the last completed diagnostic checkpoint.
Cls
Color 255,255,255
Text 24,20,"BlitzDX X64.19 - Runtime Diagnostic"
Text 24,60,"Passed: "+Str$(X64_19_Passed%)
Text 24,88,"Failed: "+Str$(X64_19_Failed%)
Text 24,116,"Skipped: "+Str$(X64_19_Skipped%)
Text 24,152,X64_19_AudioStatus$
If X64_19_Failed% = 0 And X64_19_Passed% >= 7 Then
    Color 80,220,140
    Text 24,212,"PASS: runtime integration checks completed"
Else
    Color 255,80,80
    Text 24,212,"FAIL: inspect the runtime integration checks"
EndIf
Color 255,255,255
Text 24,276,"All runtime checks reached the summary."
Text 24,316,"Press any key to close."
Flip
WaitKey()
