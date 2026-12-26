#define MyAppName "Shooter 02"
#define MyAppVersion "0.1.6"
#define MyAppPublisher "SKII"

[Setup]
AppId={{AC6DF449-738C-4B1F-99DB-A0F8BCA42358}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
VersionInfoVersion=0.1.6.0
VersionInfoProductName={#MyAppName}
VersionInfoCompany={#MyAppPublisher}
VersionInfoDescription=Shooter 02 installer
DefaultDirName={localappdata}\Programs\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir=dist
OutputBaseFilename=Shooter-02-Setup-{#MyAppVersion}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
UninstallDisplayName={#MyAppName}
UninstallDisplayIcon={app}\Shooter 02.exe
CloseApplications=yes
RestartApplications=no

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
#if DirExists(SourcePath + "\build\USC")
Source: "build\USC\03_PROJECTILES\*.wav"; DestDir: "{userappdata}\SKII\Shooter 02\Samples\03_PROJECTILES"; Flags: onlyifdoesntexist recursesubdirs uninsneveruninstall
#endif
#if DirExists(SourcePath + "\build\RetroFinal")
Source: "build\RetroFinal\*.wav"; DestDir: "{userappdata}\SKII\Shooter 02\Samples\14_RETRO\Retro Hollywood\Edited"; Flags: onlyifdoesntexist uninsneveruninstall
#endif
Source: "build\Shooter02_artefacts\Release\Standalone\Shooter 02.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "build\Shooter02_artefacts\Release\VST3\Shooter 02.vst3\*"; DestDir: "{localappdata}\Programs\Common\VST3\Shooter 02.vst3"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\Shooter 02.exe"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\Shooter 02.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\Shooter 02.exe"; Description: "{cm:LaunchProgram,{#MyAppName}}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
Type: filesandordirs; Name: "{localappdata}\Programs\Common\VST3\Shooter 02.vst3"
