X64_32_File = WriteFile("X64.32-Debugger-Smoke.result")
If X64_32_File = 0 Then End
WriteLine X64_32_File, "OK"
CloseFile X64_32_File
End
