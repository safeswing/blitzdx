; BlitzDX X64.22 - variable-count integer shift smoke test

X64_22_File% = WriteFile("X64.22-Variable-Shifts.bin")
If X64_22_File% = 0 Then End

X64_22_Count% = 3
X64_22_Left% = 5
WriteInt(X64_22_File%,X64_22_Left% Shl X64_22_Count%)

X64_22_Count% = 4
X64_22_Left% = 32
WriteInt(X64_22_File%,X64_22_Left% Shr X64_22_Count%)

X64_22_Count% = 2
X64_22_Left% = -16
WriteInt(X64_22_File%,X64_22_Left% Sar X64_22_Count%)

CloseFile(X64_22_File%)
End
