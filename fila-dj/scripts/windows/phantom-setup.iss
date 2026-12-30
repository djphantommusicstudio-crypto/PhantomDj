; PHANTOM — Offline Windows 10/11 x64 Inno Setup 6 Installer
; Produces: dist\PHANTOM-Setup-x64.exe
; Preserves all user data outside {app}:
;   - Library, cues, playlists, Concert Scenes, Phantom Link keys: %LOCALAPPDATA%\DjFila
;   - Recordings: %USERPROFILE%\Music\DjFila\Recordings
;   - Preferences: HKCU\Software\DjFila\Studio

#define MyAppName "PHANTOM"
#define MyAppVersion "0.7.0"
#define MyAppBuild "109"
#define MyAppPublisher "PHANTOM Audio"
#define MyAppExeName "PHANTOM.exe"
#define StageDir "..\..\build\windows-stage\PHANTOM"

[Setup]
AppId={{8D6B2A14-4C9E-4B18-9F52-7B01A5C4D109}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion} (Build {#MyAppBuild})
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
AllowNoIcons=yes
LicenseFile=..\..\docs\THIRD_PARTY_LICENSES.txt
OutputDir=..\..\dist
OutputBaseFilename=PHANTOM-Setup-x64
SetupIconFile=..\..\native_app\resources\windows\phantom.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
DisableProgramGroupPage=auto

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Comment: "PHANTOM — Command the Sound"
Name: "{group}\Uninstall {#MyAppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon; Comment: "PHANTOM — Command the Sound"

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
