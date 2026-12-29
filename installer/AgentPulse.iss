; Inno Setup 6 Script for AgentPulse (Windows 10 / 11 x64)
; User-level installer (no UAC admin required), Desktop shortcut, Autostart option, Bilingual EN/ZH

#ifndef AppVersion
  #define AppVersion "1.2.0"
#endif

[Setup]
AppId={{8D7E4B63-4F2A-4D2C-9E3B-6A1F7C2B9011}
AppName=AgentPulse
AppVersion={#AppVersion}
AppVerName=AgentPulse {#AppVersion}
AppPublisher=AgentPulse Contributors
AppPublisherURL=https://github.com/wangyitu1999/agent-pulse
AppSupportURL=https://github.com/wangyitu1999/agent-pulse/issues
AppUpdatesURL=https://github.com/wangyitu1999/agent-pulse/releases
DefaultDirName={localappdata}\Programs\AgentPulse
DefaultGroupName=AgentPulse
AllowNoIcons=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\dist
OutputBaseFilename=AgentPulse-Setup-v{#AppVersion}-windows-x64
SetupIconFile=..\resources\AgentPulse.ico
UninstallDisplayIcon={app}\AgentPulse.exe
UninstallDisplayName=AgentPulse
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
AppMutex=Local\AgentPulse_SingleInstance_Mutex
CloseApplications=yes
RestartApplications=no
LicenseFile=..\LICENSE

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
english.AutoStartTask=Launch AgentPulse automatically when Windows starts
english.DesktopShortcutTask=Create a Desktop shortcut
english.LaunchAfterInstall=Launch AgentPulse now

[Tasks]
Name: "desktopicon"; Description: "{cm:DesktopShortcutTask}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "autostart"; Description: "{cm:AutoStartTask}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "..\bin\AgentPulse.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.zh-CN.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\CHANGELOG.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\AgentPulse"; Filename: "{app}\AgentPulse.exe"; IconFilename: "{app}\AgentPulse.exe"
Name: "{group}\Uninstall AgentPulse"; Filename: "{uninstallexe}"
Name: "{autodesktop}\AgentPulse"; Filename: "{app}\AgentPulse.exe"; IconFilename: "{app}\AgentPulse.exe"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "AgentPulse"; ValueData: """{app}\AgentPulse.exe"""; Flags: uninsdeletevalue; Tasks: autostart

[Run]
Filename: "{app}\AgentPulse.exe"; Description: "{cm:LaunchAfterInstall}"; Flags: nowait postinstall skipifsilent
