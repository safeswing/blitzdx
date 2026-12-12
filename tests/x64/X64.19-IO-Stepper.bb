; BlitzDX X64.19 - WriteFile / WriteLine / CloseFile isolation stepper
; Static checkpoints are deliberately inline: no helper function, no string parameter.

Graphics 640,360,0,2
SetBuffer FrontBuffer()
Cls
Color 255,255,255
Text 24,20,"BlitzDX X64.19 - File Stream Stepper"
Color 80,220,140
Text 24,76,"CHECKPOINT 00: 2D graphics ready"
Text 24,108,"Next operation: WriteFile"
Flip

X64_19_Stream = WriteFile("X64.19-IO-Stepper.txt")

Cls
Color 255,255,255
Text 24,20,"BlitzDX X64.19 - File Stream Stepper"
Color 80,220,140
Text 24,76,"CHECKPOINT 01: WriteFile returned"
Text 24,108,"Next operation: WriteLine"
Flip

If X64_19_Stream <> 0 Then
    WriteLine(X64_19_Stream,"BlitzDX X64.19 stream stepper")

    Cls
    Color 255,255,255
    Text 24,20,"BlitzDX X64.19 - File Stream Stepper"
    Color 80,220,140
    Text 24,76,"CHECKPOINT 02: WriteLine returned"
    Text 24,108,"Next operation: FilePos"
    Flip

    X64_19_Position = FilePos(X64_19_Stream)

    Cls
    Color 255,255,255
    Text 24,20,"BlitzDX X64.19 - File Stream Stepper"
    Color 80,220,140
    Text 24,76,"CHECKPOINT 02B: FilePos returned"
    Text 24,108,"Next operation: CloseFile"
    Flip

    CloseFile(X64_19_Stream)

    Cls
    Color 255,255,255
    Text 24,20,"BlitzDX X64.19 - File Stream Stepper"
    Color 80,220,140
    Text 24,76,"CHECKPOINT 03: CloseFile returned"
    Text 24,108,"Stream sequence completed"
    Flip
Else
    Cls
    Color 255,255,255
    Text 24,20,"BlitzDX X64.19 - File Stream Stepper"
    Color 255,80,80
    Text 24,76,"CHECKPOINT 01B: WriteFile returned NULL"
    Flip
EndIf

Delay 2500
End
