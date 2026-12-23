#define Dependency_NoUpdateReadyMemo
#include "CodeDependencies.iss"

; osci-motion is a standalone app (no plug-ins), so unlike osci-render and
; sosci it doesn't use CommonProductInstaller.iss and its VST3 page.
#define MyAppName "osci-motion"
#define MyAppVersion "0.1.2.20"
#define MyAppPublisher "James H Ball"
#define MyAppURL "https://osci-render.com"
#define MyAppExeName "osci-motion.exe"
#define MyAppAssocName MyAppName + " Project"
#define MyAppAssocExt ".osci-motion"
#define MyAppAssocKey StringChange(MyAppAssocName, " ", "") + MyAppAssocExt
#define ProjectRoot AddBackslash(SourcePath) + "..\\"
#define MyAppStandaloneSource ProjectRoot + "Builds\\osci-motion\\VisualStudio2022\\x64\\Release\\Standalone Plugin\\" + MyAppExeName
#define TextureInteropSpoutLibrarySource ProjectRoot + "modules\\osci_texture_interop\\third_party\\spout2\\2.007.017\\windows\\x64\\SpoutLibrary.dll"

[Setup]
AppId={{6B0E7C1D-4A52-4F3E-9C61-2E8D5B7A9F14}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}
DefaultDirName={autopf}\{#MyAppName}
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
ChangesAssociations=yes
ChangesEnvironment=yes
DisableProgramGroupPage=yes
OutputDir=build
OutputBaseFilename={#MyAppName}
Compression=lzma
SolidCompression=yes
WizardStyle=modern

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "deletefiles"; Description: "Remove any existing settings (Clean installation)"; Flags: unchecked

[Files]
Source: "{#MyAppStandaloneSource}"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StringChange(MyAppStandaloneSource, '.exe', '.com')}"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#TextureInteropSpoutLibrarySource}"; DestDir: "{commonappdata}\osci-render"; DestName: "SpoutLibrary.dll"; Flags: ignoreversion

[InstallDelete]
Type: files; Name: {userappdata}\{#MyAppName}\{#MyAppName}.settings; Tasks: deletefiles

[Registry]
Root: HKA; Subkey: "Software\Classes\{#MyAppAssocExt}\OpenWithProgids"; ValueType: string; ValueName: "{#MyAppAssocKey}"; ValueData: ""; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\{#MyAppAssocKey}"; ValueType: string; ValueName: ""; ValueData: "{#MyAppAssocName}"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\{#MyAppAssocKey}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\{#MyAppExeName},0"
Root: HKA; Subkey: "Software\Classes\{#MyAppAssocKey}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKA; Subkey: "Software\Classes\Applications\{#MyAppExeName}\SupportedTypes"; ValueType: string; ValueName: "{#MyAppAssocExt}"; ValueData: ""

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent

[Code]
const
  EnvironmentKey = 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment';

function InitializeSetup: Boolean;
begin
  Dependency_AddVC2015To2022;
  Result := True;
end;

// "osci-motion" works in a terminal: the app's folder is on the PATH while
// it's installed. The rest of the PATH is kept exactly as it was, and is left
// alone if it can't be read.
procedure AddToPath(Folder: String);
var
  Path: String;
begin
  if not RegQueryStringValue(HKLM, EnvironmentKey, 'Path', Path) then Exit;
  if Pos(';' + Lowercase(Folder) + ';', ';' + Lowercase(Path) + ';') > 0 then Exit;
  if (Path <> '') and (Path[Length(Path)] <> ';') then Path := Path + ';';
  RegWriteExpandStringValue(HKLM, EnvironmentKey, 'Path', Path + Folder);
end;

procedure RemoveFromPath(Folder: String);
var
  Path: String;
  At: Integer;
begin
  if not RegQueryStringValue(HKLM, EnvironmentKey, 'Path', Path) then Exit;
  At := Pos(';' + Lowercase(Folder) + ';', ';' + Lowercase(Path) + ';');
  if At = 0 then Exit;
  // With the semicolon before it, or after it when it comes first.
  if At > 1 then Delete(Path, At - 1, Length(Folder) + 1) else Delete(Path, 1, Length(Folder) + 1);
  RegWriteExpandStringValue(HKLM, EnvironmentKey, 'Path', Path);
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then AddToPath(ExpandConstant('{app}'));
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then RemoveFromPath(ExpandConstant('{app}'));
end;
