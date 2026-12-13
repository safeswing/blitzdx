Type Player
    Field mesh
    Field moveSpeed: Float
    Field isAlive: Bool
End Type

Var p = New Player()
p\mesh = 7
p\moveSpeed = 0.05
p\isAlive = True

X64_31_File = WriteFile("X64.31-Modern-Object-Runtime.result")
If X64_31_File = 0 Then End
WriteLine X64_31_File, "OK"
CloseFile X64_31_File
End
