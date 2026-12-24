; OBS AutoReplay installer (Inno Setup 6)
; The version comes from plugin/CMakeLists.txt (build-installer.cmd passes /DMyAppVersion=...).
#ifndef MyAppVersion
  #define MyAppVersion "0.0.0"
#endif

[Setup]
AppId={{7B3F2C1E-5A94-4D8B-9E26-C0A1F4D7B358}
AppName=OBS AutoReplay
AppVersion={#MyAppVersion}
AppPublisher=ItsTatsuya
AppPublisherURL=https://github.com/ItsTatsuya/obs-autoreplay
AppSupportURL=https://github.com/ItsTatsuya/obs-autoreplay/issues
DefaultDirName={commonappdata}\obs-studio\plugins\obs-autoreplay
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
Uninstallable=yes
UninstallDisplayName=OBS AutoReplay
OutputDir=Output
OutputBaseFilename=obs-autoreplay-{#MyAppVersion}-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
SetupLogging=yes
CloseApplications=no

[Tasks]
Name: "autostart"; Description: "Start OBS automatically at Windows sign-in (minimized, with administrator rights for best recording performance)"

[Files]
Source: "..\plugin\build\obs-autoreplay.dll"; DestDir: "{app}\bin\64bit"; Flags: ignoreversion
Source: "..\plugin\build\obs-autoreplay.pdb"; DestDir: "{app}\bin\64bit"; Flags: ignoreversion skipifsourcedoesntexist
; the build folder holds the strings from plugin\data plus the voice model
Source: "..\plugin\build\data\*"; DestDir: "{app}\data"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "register-task.ps1"; DestDir: "{tmp}"; Flags: deleteafterinstall; Tasks: autostart

[Run]
Filename: "{sys}\WindowsPowerShell\v1.0\powershell.exe"; \
  Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{tmp}\register-task.ps1"" -ObsDir ""{code:GetObsDir}"" -User ""{code:GetTaskUser}"""; \
  Flags: runhidden waituntilterminated; Tasks: autostart; StatusMsg: "Registering OBS autostart task..."
Filename: "{code:GetObsExe}"; WorkingDir: "{code:GetObsBinDir}"; Description: "Launch OBS now"; \
  Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallRun]
Filename: "{sys}\schtasks.exe"; Parameters: "/Delete /TN ""OBS AutoReplay"" /F"; \
  Flags: runhidden waituntilterminated; RunOnceId: "RemoveAutoReplayTask"

[UninstallDelete]
Type: filesandordirs; Name: "{app}"

[Code]
var
  ObsDirCache: String;

function GetObsDir(Param: String): String;
var
  S: String;
begin
  if ObsDirCache = '' then
  begin
    S := '';
    if not RegQueryStringValue(HKLM64, 'SOFTWARE\OBS Studio', '', S) then
      if not RegQueryStringValue(HKLM32, 'SOFTWARE\OBS Studio', '', S) then
        S := '';
    if (S = '') or not FileExists(AddBackslash(S) + 'bin\64bit\obs64.exe') then
      S := ExpandConstant('{commonpf64}\obs-studio');
    ObsDirCache := RemoveBackslash(S);
  end;
  Result := ObsDirCache;
end;

function GetObsBinDir(Param: String): String;
begin
  Result := GetObsDir('') + '\bin\64bit';
end;

function GetObsExe(Param: String): String;
begin
  Result := GetObsBinDir('') + '\obs64.exe';
end;

function GetTaskUser(Param: String): String;
var
  Dom, Usr: String;
begin
  Dom := GetEnv('USERDOMAIN');
  Usr := GetEnv('USERNAME');
  if Usr = '' then
    Usr := ExpandConstant('{username}');
  if Dom = '' then
    Result := Usr
  else
    Result := Dom + '\' + Usr;
end;

function IsObsRunning: Boolean;
var
  Tmp, Cmd: String;
  Code: Integer;
  OutText: AnsiString;
begin
  Result := False;
  Tmp := ExpandConstant('{tmp}\obs-tasklist.txt');
  Cmd := '/C tasklist /FI "IMAGENAME eq obs64.exe" /NH > "' + Tmp + '" 2>&1';
  if Exec(ExpandConstant('{cmd}'), Cmd, '', SW_HIDE, ewWaitUntilTerminated, Code) then
    if LoadStringFromFile(Tmp, OutText) then
      Result := Pos('obs64.exe', LowerCase(String(OutText))) > 0;
  DeleteFile(Tmp);
end;

function InitializeSetup: Boolean;
var
  S: String;
begin
  Result := True;
  if not (RegQueryStringValue(HKLM64, 'SOFTWARE\OBS Studio', '', S) or
          RegQueryStringValue(HKLM32, 'SOFTWARE\OBS Studio', '', S)) then
  begin
    { With /SUPPRESSMSGBOXES the answer is No: a silent install aborts when OBS is missing. }
    Result := SuppressibleMsgBox('OBS Studio was not found. Install OBS Studio 33 or newer first.' + #13#10#13#10 +
                     'Continue installing anyway?', mbConfirmation, MB_YESNO or MB_DEFBUTTON2, IDNO) = IDYES;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  while IsObsRunning do
  begin
    if WizardSilent then
    begin
      Result := 'OBS Studio (obs64.exe) is running. Close it and run setup again.';
      Exit;
    end;
    if MsgBox('OBS Studio is running. Please close OBS, then click Retry.',
              mbError, MB_RETRYCANCEL) = IDCANCEL then
    begin
      Result := 'Installation cancelled because OBS Studio is running.';
      Exit;
    end;
  end;
end;

function InitializeUninstall: Boolean;
begin
  Result := True;
  while IsObsRunning do
  begin
    if UninstallSilent then
    begin
      Result := False;
      Exit;
    end;
    if MsgBox('OBS Studio is running. Please close OBS, then click Retry.',
              mbError, MB_RETRYCANCEL) = IDCANCEL then
    begin
      Result := False;
      Exit;
    end;
  end;
end;
