; ==========================================
; BlitzDX Modern Syntax Test Script
; ==========================================

Graphics3D 800, 600, 32, 2
SetBuffer BackBuffer()

; 1. Define a Custom Type
Type Player
    Field mesh
    Field moveSpeed: float
    Field isAlive: bool
End Type

; 2. Test Type Inference ('var') & Constructor 'New Player()'
var p = New Player()
p\mesh = CreateCube()
p\moveSpeed = 0.05
p\isAlive = True

; 3. Test Colon Type Annotations & C-Style Prefix Types
Local rotSpeed: float = 1.5
float camDistance = -5.0
Local spinEnabled: bool = True
int frameCount = 0

; Setup Camera & Light
Local cam = CreateCamera()
PositionEntity cam, 0, 1, camDistance
Local light = CreateLight()

; Main Loop
While Not KeyHit(1) ; Esc to quit
    frameCount = frameCount + 1

    ; Toggle spinning with Spacebar (tests 'bool')
    If KeyHit(57) Then
        spinEnabled = Not spinEnabled
    EndIf

    ; Move cube left/right with Arrow keys (tests 'float' field)
    If KeyDown(203) Then MoveEntity p\mesh, -p\moveSpeed, 0, 0
    If KeyDown(205) Then MoveEntity p\mesh, p\moveSpeed, 0, 0

    ; Rotate cube if active
    If spinEnabled And p\isAlive Then
        TurnEntity p\mesh, 0, rotSpeed, 0
    EndIf

    RenderWorld

    ; On-screen debug output
    Text 10, 10, "BlitzDX New Syntax Test - Working!"
    Text 10, 30, "Frame Count (int): " + frameCount
    Text 10, 50, "Spin Enabled (bool): " + spinEnabled + " [Press SPACE to toggle]"
    Text 10, 70, "Move Cube: Left / Right Arrows | ESC to Exit"

    Flip
Wend

End