; BlitzDX X64.19 - focused WriteFile isolation test
; No source/runtime changes. This case moves WriteFile to a controlled point.
Function X64_19_Stage(message$)
    Cls
    Color 255,255,255
    Text 24,20,"BlitzDX X64.19 - WriteFile Isolation"
    Color 80,220,140
    Text 24,76,message$
    Color 200,200,200
    Text 24,128,"The next operation is the WriteFile test."
    Flip
End Function

Graphics 640,360,0,2
SetBuffer FrontBuffer()
X64_19_Stage("2D compatibility graphics ready")
Graphics3D 640,360,0,2
SetBuffer BackBuffer()
X64_19_Stage("Graphics3D returned")
X64_19_Camera = CreateCamera()
X64_19_Cube = CreateCube()
X64_19_Stage("Camera and cube calls returned")
Flip
X64_19_Stage("CHECKPOINT: explicit DX12 Flip returned; next call is WriteFile")

X64_19_Stage("CHECKPOINT: next operation is WriteFile")
X64_19_Stream = WriteFile("X64.19-IO-04-After-DX12-Flip.txt")
If X64_19_Stream <> 0 Then
    WriteLine(X64_19_Stream,"BlitzDX X64.19 IO isolation completed")
    CloseFile(X64_19_Stream)
EndIf
X64_19_Stage("RETURNED: filesystem sequence completed; external runner checks the file")
Delay 700
End
