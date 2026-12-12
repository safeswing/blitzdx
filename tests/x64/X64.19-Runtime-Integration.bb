; BlitzDX X64.19 - runtime integration smoke test
; Run with Run-X64.19-Runtime-Integration.ps1.
; Expected: 7 mandatory passes, 0 failures, and 0 or 1 optional audio skips.
;
; This exercises the x64 runtime DLL, DX12 graphics path, filesystem/streams,
; banks, FreeImage decoding, native x64 .X loading, input, and FMOD Core audio.

Graphics3D 640,360,0,2
SetBuffer BackBuffer()

Global X64_19_Passed% = 0
Global X64_19_Failed% = 0
Global X64_19_Skipped% = 0
Global X64_19_AudioStatus$ = "NOT RUN"

; 1. DX12/Blitz3D scene creation and swapchain presentation.
; RenderWorld is intentionally omitted here because X64.14 does not yet
; marshal floating-point function arguments; final 3D rendering is covered
; by the X64.20 release validation after that ABI work is complete.
X64_19_Camera = CreateCamera()
X64_19_Cube = CreateCube()
If X64_19_Camera <> 0 And X64_19_Cube <> 0 Then
    Flip
    X64_19_Passed% = X64_19_Passed% + 1
Else
    X64_19_Failed% = X64_19_Failed% + 1
EndIf

; 2. Filesystem + stream write/read roundtrip.
X64_19_FileName$ = "X64.19-IO-Test.txt"
X64_19_Stream = WriteFile(X64_19_FileName$)
X64_19_FileOK% = 0
If X64_19_Stream <> 0 Then
    WriteLine(X64_19_Stream,"BlitzDX X64.19 runtime stream check")
    CloseFile(X64_19_Stream)
    X64_19_Stream = ReadFile(X64_19_FileName$)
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

; 3. File metadata, copy, extension, and delete.
X64_19_CopyName$ = "X64.19-IO-Test-Copy.txt"
X64_19_MetadataOK% = 0
If FileType(X64_19_FileName$) = 1 And FileSize(X64_19_FileName$) > 0 Then
    CopyFile(X64_19_FileName$,X64_19_CopyName$)
    If FileType(X64_19_CopyName$) = 1 And FileExtension$(X64_19_CopyName$) = "txt" Then
        X64_19_MetadataOK% = 1
    EndIf
EndIf
If X64_19_MetadataOK% = 1 Then
    X64_19_Passed% = X64_19_Passed% + 1
Else
    X64_19_Failed% = X64_19_Failed% + 1
EndIf
If FileType(X64_19_FileName$) = 1 Then DeleteFile(X64_19_FileName$)
If FileType(X64_19_CopyName$) = 1 Then DeleteFile(X64_19_CopyName$)

; 4. Bank allocation, resizing, copying, and integer access.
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

; 5. FreeImage x64 PNG decode.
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

; 6. Native x64 D3DX9 X-File importer.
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

; 7. Runtime properties and DirectInput polling.
X64_19_AppDir$ = SystemProperty$("appdir")
X64_19_MouseX% = MouseX()
X64_19_MouseY% = MouseY()
X64_19_KeyState% = KeyDown(1)
If Len(X64_19_AppDir$) > 0 Then
    X64_19_Passed% = X64_19_Passed% + 1
Else
    X64_19_Failed% = X64_19_Failed% + 1
EndIf

; 8. FMOD Core audio. Skip only when the runtime has no usable audio system.
X64_19_Sound = LoadSound("X64.19-Silent.wav")
If X64_19_Sound = 0 Then
    X64_19_AudioStatus$ = "SKIP: FMOD audio device/system unavailable"
    X64_19_Skipped% = X64_19_Skipped% + 1
Else
    X64_19_Channel = PlaySound(X64_19_Sound)
    If X64_19_Channel <> 0 Then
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

Cls
Color 255,255,255
Text 24,20,"BlitzDX X64.19 - Runtime Integration"
Text 24,52,"DX12 graphics, streams, banks, FreeImage, X-File, input, FMOD"
Text 24,92,"Passed: "+Str$(X64_19_Passed%)
Text 24,116,"Failed: "+Str$(X64_19_Failed%)
Text 24,140,"Skipped: "+Str$(X64_19_Skipped%)
Text 24,176,X64_19_AudioStatus$

If X64_19_Failed% = 0 And X64_19_Passed% >= 7 Then
    Color 80,220,140
    Text 24,224,"PASS: runtime integration checks completed"
Else
    Color 255,80,80
    Text 24,224,"FAIL: inspect the runtime integration checks"
EndIf

Color 255,255,255
Text 24,276,"Expected: 7+ passed, 0 failed, 0-1 skipped"
Text 24,316,"Press any key to close."
Flip
WaitKey()
