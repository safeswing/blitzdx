; BlitzDX X64.26 - aligned x64 object headers and pooled object slots

Type X64_26_Record
	Field serial%
	Field caption$
	Field checksum%
End Type

Global X64_26_Items.X64_26_Record[700]

For X64_26_Index%=0 To 699
	X64_26_Items[X64_26_Index%] = New X64_26_Record
	X64_26_Items[X64_26_Index%]\serial% = X64_26_Index%
	X64_26_Items[X64_26_Index%]\caption$ = "aligned object field"
	X64_26_Items[X64_26_Index%]\checksum% = X64_26_Index% * 3 + 7
Next

X64_26_Valid%=1
For X64_26_Index%=0 To 699
	If X64_26_Items[X64_26_Index%]\serial% <> X64_26_Index% Or X64_26_Items[X64_26_Index%]\caption$ <> "aligned object field" Or X64_26_Items[X64_26_Index%]\checksum% <> X64_26_Index% * 3 + 7 Then
		X64_26_Valid%=0
	EndIf
Next

X64_26_File%=WriteFile("X64.26-Object-Field-Alignment.bin")
If X64_26_File%=0 Then End
WriteInt(X64_26_File%,X64_26_Valid%)
CloseFile(X64_26_File%)
End
