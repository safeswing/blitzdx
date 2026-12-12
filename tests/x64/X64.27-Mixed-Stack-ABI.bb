; BlitzDX X64.27 - runtime verification of mixed x64 user-function ABI slots

Type X64_27_Record
	Field serial%
End Type

Function X64_27_Mixed#(expected%,fraction#,item.X64_27_Record,caption$,stream%,tail#)
	Local valid%
	valid%=0
	If expected%=27 And item\serial%=2700 And caption$="mixed x64 stack ABI" And tail# > 0.49 And tail# < 0.51 Then valid%=1
	WriteInt(stream%,valid%)
	If valid%=1 Then Return fraction#+tail#
	Return -1.0
End Function

Function X64_27_Echo$(text$,a%,b%,c%,d%)
	If a%=1 And b%=2 And c%=3 And d%=4 Then Return text$
	Return "bad string return"
End Function

X64_27_Item.X64_27_Record=New X64_27_Record
X64_27_Item\serial%=2700
X64_27_Stream%=WriteFile("X64.27-Mixed-Stack-ABI.bin")
If X64_27_Stream%=0 Then End

X64_27_Result#=X64_27_Mixed(27,1.25,X64_27_Item,"mixed x64 stack ABI",X64_27_Stream%,0.5)
X64_27_Returned$=X64_27_Echo("x64 pointer return",1,2,3,4)
If X64_27_Result# > 1.74 And X64_27_Result# < 1.76 And X64_27_Returned$="x64 pointer return" Then
	WriteInt(X64_27_Stream%,1)
Else
	WriteInt(X64_27_Stream%,0)
EndIf

CloseFile(X64_27_Stream%)
Delete X64_27_Item
End
