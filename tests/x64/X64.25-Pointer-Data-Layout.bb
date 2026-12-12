; BlitzDX X64.25 - pointer-valued array, vector, and object-field layout test

Type X64_25_Record
	Field serial%
	Field weight#
	Field caption$
End Type

Global X64_25_Vector$[3]
Dim X64_25_Array$(2)

X64_25_Array$(0) = "first"
X64_25_Array$(1) = "second"
X64_25_Array$(2) = "third"
X64_25_Vector[0] = "north"
X64_25_Vector[1] = "east"
X64_25_Vector[2] = "west"

X64_25_Item.X64_25_Record = New X64_25_Record
X64_25_Item\serial% = 25
X64_25_Item\weight# = 3.5
X64_25_Item\caption$ = "record pointer field"

X64_25_File% = WriteFile("X64.25-Pointer-Data-Layout.bin")
If X64_25_File% = 0 Then End
If X64_25_Array$(0) = "first" And X64_25_Array$(2) = "third" And X64_25_Vector[1] = "east" And X64_25_Item\serial% = 25 And X64_25_Item\weight# > 3.49 And X64_25_Item\weight# < 3.51 And X64_25_Item\caption$ = "record pointer field" Then
	WriteInt(X64_25_File%,1)
Else
	WriteInt(X64_25_File%,0)
EndIf
CloseFile(X64_25_File%)
Delete X64_25_Item
End
