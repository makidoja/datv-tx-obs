; DATV-TX for OBS - Windows installer (Inno Setup 6)
; Puts the plugin where OBS looks for it and an OBS update leaves it alone: C:\ProgramData\obs-studio\plugins\datv-tx-obs

#define MyAppName "DATV-TX for OBS"
#ifndef MyAppVersion
  #define MyAppVersion "0.0.0-dev"
#endif
#ifndef MyBuildDir
  #define MyBuildDir "..\release\RelWithDebInfo\datv-tx-obs"
#endif

[Setup]
AppId={{9E4A1C27-58B3-4D0F-A6E2-3C7B91D04F58}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher=M0CKE
AppPublisherURL=https://github.com/makidoja/datv-tx-obs
AppSupportURL=https://github.com/makidoja/datv-tx-obs/issues
DefaultDirName={commonappdata}\obs-studio\plugins\datv-tx-obs
DisableDirPage=yes
DisableProgramGroupPage=yes
DefaultGroupName={#MyAppName}
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\release
OutputBaseFilename=datv-tx-obs-{#MyAppVersion}-windows-x64-Installer
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
UninstallDisplayName={#MyAppName}
LicenseFile=..\LICENSE
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[InstallDelete]
; an older version's program files (the settings are elsewhere and are kept)
Type: filesandordirs; Name: "{app}\bin"
Type: filesandordirs; Name: "{app}\data\modulator"

[Files]
Source: "{#MyBuildDir}\*"; DestDir: "{app}"; Excludes: "*.pdb"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\DATV-TX for OBS Help"; Filename: "{app}\data\HELP.html"
Name: "{group}\Uninstall DATV-TX for OBS"; Filename: "{uninstallexe}"

[Run]
Filename: "{app}\data\HELP.html"; Description: "Open the help"; Flags: postinstall shellexec skipifsilent nowait

[Code]
function ObsRunning(): Boolean;
var
  Code: Integer;
begin
  Result := Exec(ExpandConstant('{cmd}'), '/C tasklist /FI "IMAGENAME eq obs64.exe" /NH | find /I "obs64.exe" >NUL', '', SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 0);
end;

function InitializeSetup(): Boolean;
begin
  Result := True;
  while ObsRunning() do
  begin
    if MsgBox('OBS Studio is running. Please close OBS, then press OK to carry on (or Cancel to stop).', mbInformation, MB_OKCANCEL) = IDCANCEL then
    begin
      Result := False;
      Exit;
    end;
  end;
  if not DirExists(ExpandConstant('{commonpf}\obs-studio')) and not DirExists(ExpandConstant('{commonappdata}\obs-studio')) then
    MsgBox('OBS Studio does not seem to be installed. The plugin will be installed anyway; OBS 31 or later is needed.', mbInformation, MB_OK);
end;

function InitializeUninstall(): Boolean;
begin
  Result := True;
  while ObsRunning() do
  begin
    if MsgBox('OBS Studio is running. Please close OBS, then press OK.', mbInformation, MB_OKCANCEL) = IDCANCEL then
    begin
      Result := False;
      Exit;
    end;
  end;
end;
