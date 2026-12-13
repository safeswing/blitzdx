; Parser regression case for modern declarations and legacy object fields.
Type Player
    Field mesh
    Field moveSpeed: Float
    Field isAlive: Bool
End Type

Var p = New Player()
p\mesh = CreateCube()
p\moveSpeed = 0.05
p\isAlive = True

Local rotSpeed: Float = 1.5
Float camDistance = -5.0
Local spinEnabled: Bool = True
Int frameCount = 0
Local cam = CreateCamera()
PositionEntity cam, 0, 1, camDistance
Local light = CreateLight()

While Not KeyHit(1)
    frameCount = frameCount + 1
    If KeyHit(57) Then
        spinEnabled = Not spinEnabled
    EndIf
    If KeyDown(203) Then MoveEntity p\mesh, -p\moveSpeed, 0, 0
    If KeyDown(205) Then MoveEntity p\mesh, p\moveSpeed, 0, 0
    If spinEnabled And p\isAlive Then TurnEntity p\mesh, 0, rotSpeed, 0
    RenderWorld
    Text 10, 10, "Modern syntax test " + frameCount
    Flip
Wend
End
