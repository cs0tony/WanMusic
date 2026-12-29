; Modified for WanMusic.
; Compile with /DBuildDir=<staged runtime> /DMyAppVersion=<project version>.
#define MyAppName "WanMusic"
#define MyAppExeName "WanMusic.exe"
#define MyAppUserModelID "WanMusicProject.WanMusic"
#ifndef BuildDir
  #error BuildDir is required
#endif
#ifndef MyAppVersion
  #error MyAppVersion is required
#endif
#if !FileExists(BuildDir + "\WanMusicPluginHost.exe")
  #error WanMusicPluginHost.exe is required
#endif

[Setup]
; This GUID belongs exclusively to WanMusic. Keep it stable across upgrades.
AppId={{D8F6E518-0B23-4F1F-9177-4417EC56D06D}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher=WanMusic Contributors
AppCopyright=Copyright (c) 2026 WanMusic Contributors
DefaultDirName={localappdata}\Programs\{#MyAppName}
UninstallDisplayIcon={app}\{#MyAppExeName}
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DisableProgramGroupPage=yes
LicenseFile=..\..\LICENSE
InfoBeforeFile=..\..\NOTICE
PrivilegesRequired=lowest
OutputDir=..\..\dist
OutputBaseFilename=WanMusic-{#MyAppVersion}-win64-setup
SetupIconFile=..\..\resources\icon.ico
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes

[Languages]
Name: "chinesesimplified"; MessagesFile: "ChineseSimplified.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#BuildDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{userprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; AppUserModelID: "{#MyAppUserModelID}"
Name: "{userdesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; AppUserModelID: "{#MyAppUserModelID}"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Classes\AppUserModelId\{#MyAppUserModelID}"; ValueType: string; ValueName: "DisplayName"; ValueData: "{#MyAppName}"; Flags: uninsdeletevalue uninsdeletekeyifempty
Root: HKCU; Subkey: "Software\Classes\AppUserModelId\{#MyAppUserModelID}"; ValueType: string; ValueName: "IconUri"; ValueData: "{app}\{#MyAppExeName}"; Flags: uninsdeletevalue uninsdeletekeyifempty

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
