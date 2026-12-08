[Setup]
OutputBaseFilename=Blitz3DSetup1108
OutputDir=.\

AppName=BlitzDX
AppVerName=BlitzDX 1.108
AppPublisher=Safeswing
AppPublisherURL=http://www.blitzbasic.com
DefaultDirName={pf}\BlitzDX
DefaultGroupName=BlitzDX

AllowRootDirectory=yes
DisableStartupPrompt=yes

[Icons]
Name: "{group}\Blitz3D"; Filename: "{app}\Blitz3D.exe"; WorkingDir: "{app}";
Name: "{group}\Uninstall Blitz3D"; Filename: "{uninstallexe}";

[Files]
Source: ".\_release\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Run]
Filename: "{app}\Blitz3D.exe"; Description: "Launch Blitz3D"; Flags: postinstall nowait skipifsilent
