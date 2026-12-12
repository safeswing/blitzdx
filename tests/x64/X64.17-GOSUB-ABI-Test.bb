; BlitzDX X64.17 - nested GOSUB / Windows x64 stack-alignment integration test
; Expected result: PASS, final value 111.
; PRINT calls inside both GOSUB bodies exercise the runtime call path.

Graphics 640,360,0
SetBuffer BackBuffer()

Global X64_17_GosubResult = 0

Gosub X64_17_Outer

Cls
Color 255,255,255
Text 24,24,"BlitzDX X64.17 - GOSUB ABI test"

If X64_17_GosubResult = 111 Then
    Color 80,220,140
    Text 24,64,"PASS: nested GOSUB returned correctly"
Else
    Color 255,80,80
    Text 24,64,"FAIL: nested GOSUB result is incorrect"
EndIf

Color 255,255,255
Text 24,120,"The PASS indicator verifies the final value is 111."
Text 24,168,"Press any key to close."
Flip
WaitKey()

.X64_17_Outer
Print "X64.17: entered outer GOSUB"
X64_17_GosubResult = X64_17_GosubResult + 1
Gosub X64_17_Inner
X64_17_GosubResult = X64_17_GosubResult + 10
Return

.X64_17_Inner
Print "X64.17: entered inner GOSUB"
X64_17_GosubResult = X64_17_GosubResult + 100
Return
