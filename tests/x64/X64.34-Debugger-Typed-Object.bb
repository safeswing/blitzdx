Type Player
    Field value%
End Type
Local p.Player
p = New Player
p\value = 9
X64_34_File = WriteFile("X64.34-Debugger-Typed-Object.result")
If X64_34_File = 0 Then End
WriteLine X64_34_File, "OK"
CloseFile X64_34_File
End
