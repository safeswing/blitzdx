; BlitzDX X64.21 - x64 floating-point ABI and runtime smoke test

Function X64_21_Mixed#(integerValue%,sample#,stream%)
	Local note$
	note$ = "X64.21 float return cleanup"
	If integerValue% <> 20 Then Return -100.0
	WriteFloat(stream%,sample#)
	Return sample# + 1.0
End Function

Graphics 640,360,0,2
SetBuffer FrontBuffer()
Cls
Color 255,255,255
Text 24,20,"BlitzDX X64.21 - Float ABI"
Text 24,64,"Testing XMM arguments, returns, arithmetic, and conversions..."
Flip

X64_21_Stream% = WriteFile("X64.21-Float-ABI.bin")
X64_21_Passed% = 0
If X64_21_Stream% <> 0 Then
	X64_21_Sample# = Sin(90)
	X64_21_Result# = X64_21_Mixed(20,X64_21_Sample#,X64_21_Stream%)
	CloseFile(X64_21_Stream%)

	X64_21_Stream% = ReadFile("X64.21-Float-ABI.bin")
	If X64_21_Stream% <> 0 Then
		X64_21_ReadBack# = ReadFloat(X64_21_Stream%)
		CloseFile(X64_21_Stream%)
		X64_21_ResultInt% = X64_21_Result#
		X64_21_RoundTrip# = X64_21_ResultInt%
		If X64_21_Result# > 1.99 And X64_21_Result# < 2.01 And X64_21_ReadBack# > 0.99 And X64_21_ReadBack# < 1.01 And X64_21_RoundTrip# = 2.0 Then
			X64_21_Passed% = 1
		EndIf
	EndIf
EndIf

Cls
Color 255,255,255
Text 24,20,"BlitzDX X64.21 - Float ABI"
If X64_21_Passed% = 1 Then
	Color 80,220,140
	Text 24,76,"PASS: float ABI, runtime math, stream handle, and float IO"
Else
	Color 255,80,80
	Text 24,76,"FAIL: check the runner output and X64.21-Float-ABI.bin"
EndIf
Flip
Delay 700
End
