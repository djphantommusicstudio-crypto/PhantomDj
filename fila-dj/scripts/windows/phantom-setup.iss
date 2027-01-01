; PHANTOM — Offline Windows 10/11 x64 Inno Setup 6 Installer
; Produces: dist\PHANTOM-Setup-x64.exe
; Preserves all user data outside {app} across in-place upgrades and uninstall:
;   - Library SQLite catalog, cues, playlists, MIDI profiles, recovery: %LOCALAPPDATA%\DjFila
;   - Waveform cache: %LOCALAPPDATA%\DjFila\cache
;   - Recordings: %USERPROFILE%\Music\DjFila\Recordings
;   - Preferences (QSettings): HKCU\Software\DjFila\Studio

#ifndef MyAppName
  #define MyAppName "PHANTOM"
#endif
#ifndef MyAppVersion
  #define MyAppVersion "0.7.0"
#endif
#ifndef MyAppBuild
  #define MyAppBuild "109"
#endif
#ifndef MyAppCommit
  #define MyAppCommit "local"
#endif
#ifndef MyAppBuildId
  #define MyAppBuildId MyAppVersion + "+" + MyAppBuild + ".g" + MyAppCommit
#endif
#define MyAppPublisher "PHANTOM Audio"
#define MyAppExeName "PHANTOM.exe"
#ifndef StageDir
  #define StageDir "..\..\build\windows-stage\PHANTOM"
#endif

[Setup]
; Stable GUID ensures in-place upgrades reuse the existing install and never duplicate uninstall entries.
AppId={{8D6B2A14-4C9E-4B18-9F52-7B01A5C4D109}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppBuildId}
AppPublisher={#MyAppPublisher}
AppComments=Offline-first native DJ workstation (source commit {#MyAppCommit})
VersionInfoVersion={#MyAppVersion}.{#MyAppBuild}
VersionInfoTextVersion={#MyAppVersion}.{#MyAppBuild}
VersionInfoProductVersion={#MyAppVersion}.{#MyAppBuild}
VersionInfoProductTextVersion={#MyAppBuildId}
VersionInfoCompany={#MyAppPublisher}
VersionInfoDescription={#MyAppName} {#MyAppBuildId} Setup
UninstallDisplayName={#MyAppName} {#MyAppVersion} (Build {#MyAppBuild})
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
UsePreviousAppDir=yes
UsePreviousGroup=yes
UsePreviousTasks=yes
DirExistsWarning=no
CloseApplications=yes
CloseApplicationsFilter=PHANTOM.exe
RestartApplications=no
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
; ignoreversion guarantees bundled Qt/FFmpeg/OpenSSL DLLs stay consistent across upgrades/downgrades.
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Comment: "PHANTOM — Command the Sound"
Name: "{group}\Uninstall {#MyAppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon; Comment: "PHANTOM — Command the Sound"

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
