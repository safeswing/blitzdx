; BlitzDX X64.29 - automated DirectX 12 graphics and shutdown smoke test
; Run with Run-X64.29-DX12-Graphics.ps1 from the repository.
; The result file is advanced after each graphics stage so a crash is localized.

X64_29_Result%=WriteFile("X64.29-START.result")
If X64_29_Result%=0 Then End
WriteLine(X64_29_Result%,"START")
CloseFile(X64_29_Result%)

; Initialize the x64 DirectX 12 graphics path and create a minimal scene.
Graphics3D 640,360,0,2
X64_29_Result%=WriteFile("X64.29-GRAPHICS3D.result")
WriteLine(X64_29_Result%,"GRAPHICS3D")
CloseFile(X64_29_Result%)

X64_29_Camera%=CreateCamera()
X64_29_Cube%=CreateCube()
If X64_29_Camera%=0 Or X64_29_Cube%=0 Then End
PositionEntity X64_29_Camera%,0,0,-5
PositionEntity X64_29_Cube%,0,0,0
CameraClsColor X64_29_Camera%,16,32,64
EntityColor X64_29_Cube%,220,120,48
RenderWorld 1.0
Flip
X64_29_Result%=WriteFile("X64.29-SCENE_RENDERED.result")
WriteLine(X64_29_Result%,"SCENE_RENDERED")
CloseFile(X64_29_Result%)

; Exercise 2D drawing over the 3D backbuffer and present a second frame.
Color 255,255,255
Text 16,16,"BlitzDX X64.29 DX12 graphics test"
Rect 16,48,80,24,False
Flip
X64_29_Result%=WriteFile("X64.29-2D_PRESENTED.result")
WriteLine(X64_29_Result%,"2D_PRESENTED")
CloseFile(X64_29_Result%)

EndGraphics
X64_29_Result%=WriteFile("X64.29-END_GRAPHICS.result")
WriteLine(X64_29_Result%,"END_GRAPHICS")
CloseFile(X64_29_Result%)
End
