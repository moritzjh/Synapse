; Inno Setup script for the Windows installer (built in CI):
;   iscc /DVersion=0.3.0 /DSource=path\to\Synapse backend\desktop\windows\installer.iss
#ifndef Version
  #define Version "0.0.0"
#endif

[Setup]
AppId={{6E7C1F0A-3B7E-4C55-9A3E-5A2F4D1C8B21}
AppName=Synapse
AppVersion={#Version}
AppPublisher=Synapse
AppPublisherURL=https://github.com/moritzjh/Synapse
DefaultDirName={autopf}\Synapse
DefaultGroupName=Synapse
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputBaseFilename=Synapse-Setup-{#Version}-windows-x64
OutputDir=..\..\..\dist-desktop
SetupIconFile=synapse.ico
UninstallDisplayIcon={app}\Synapse.exe
Compression=lzma2/max
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
WizardStyle=modern
; in-app updates run this installer silently while Synapse is closing
CloseApplications=force
RestartApplications=no

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "de"; MessagesFile: "compiler:Languages\German.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "{#Source}\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion

[Icons]
Name: "{autoprograms}\Synapse"; Filename: "{app}\Synapse.exe"
Name: "{autodesktop}\Synapse"; Filename: "{app}\Synapse.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\Synapse.exe"; Description: "{cm:LaunchProgram,Synapse}"; Flags: nowait postinstall skipifsilent
; after an in-app update (silent install) start Synapse again
Filename: "{app}\Synapse.exe"; Flags: nowait; Check: WizardSilent
