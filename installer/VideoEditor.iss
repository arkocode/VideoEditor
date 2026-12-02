#ifndef AppVersion
  #error AppVersion must be supplied by package-installer.ps1
#endif
#ifndef PayloadDir
  #error PayloadDir must be supplied by package-installer.ps1
#endif
#ifndef ReleaseDir
  #error ReleaseDir must be supplied by package-installer.ps1
#endif

[Setup]
AppId={{4D1B89C1-1D9F-4F29-A5A0-B3803D770579}
AppName=VideoEditor
AppVersion={#AppVersion}
AppPublisher=VideoEditor
AppPublisherURL=https://github.com/arkocode/VideoEditor
AppSupportURL=https://github.com/arkocode/VideoEditor/issues
AppUpdatesURL=https://github.com/arkocode/VideoEditor/releases
DefaultDirName={localappdata}\Programs\VideoEditor
DefaultGroupName=VideoEditor
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
UninstallDisplayIcon={app}\VideoEditor.exe
OutputDir={#ReleaseDir}
OutputBaseFilename=VideoEditor-{#AppVersion}-windows-x64-setup
Compression=lzma2/fast
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes
CloseApplications=yes
RestartApplications=no

[Tasks]
Name: desktopicon; Description: "Create a desktop shortcut"; Flags: unchecked

[Files]
Source: "{#PayloadDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\VideoEditor"; Filename: "{app}\VideoEditor.exe"
Name: "{userdesktop}\VideoEditor"; Filename: "{app}\VideoEditor.exe"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Classes\.veproj\OpenWithProgids"; ValueType: string; ValueName: "VideoEditor.Project"; ValueData: ""; Flags: uninsdeletevalue
Root: HKCU; Subkey: "Software\Classes\VideoEditor.Project"; ValueType: string; ValueData: "VideoEditor Project"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\VideoEditor.Project\DefaultIcon"; ValueType: string; ValueData: "{app}\VideoEditor.exe,0"
Root: HKCU; Subkey: "Software\Classes\VideoEditor.Project\shell\open\command"; ValueType: string; ValueData: """{app}\VideoEditor.exe"" ""%1"""

[Run]
Filename: "{app}\VideoEditor.exe"; Description: "Launch VideoEditor"; Flags: nowait postinstall skipifsilent
