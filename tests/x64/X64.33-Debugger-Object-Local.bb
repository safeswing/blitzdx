Type Player
    Field value%
End Type
Local p.Player
X64_33_File = WriteFile("X64.33-Debugger-Object-Local.result")
If X64_33_File = 0 Then End
WriteLine X64_33_File, "OK"
CloseFile X64_33_File
End
