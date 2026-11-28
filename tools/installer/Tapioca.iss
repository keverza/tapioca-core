; Build with package.py. All inputs are prepared before ISCC runs.
#ifndef Stage
  #error Stage must name the validated offline staging directory
#endif

[Setup]
AppId={{1EB80A67-1EE5-4BE9-9B51-5FA238995FAA}
AppName=Tapioca for Archicad 29
AppVersion={#Version}
AppVerName=Tapioca {#Version} ({#BuildId}) for Archicad 29
AppPublisher=Tapioca
DefaultDirName={localappdata}\Tapioca
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir={#Output}
OutputBaseFilename=Tapioca-AC29-{#Version}-{#BuildId}-x64-Setup
Compression=lzma2
SolidCompression=yes
SetupLogging=yes
UninstallDisplayIcon={app}\AddOn\Tapioca.apx
UninstallFilesDir={app}\Uninstall
CloseApplications=no
RestartApplications=no
SetupMutex=TapiocaInstallerAC29
UsePreviousAppDir=no
LicenseFile={#Stage}\AddOn\LICENSE

[Files]
Source: "{#Stage}\AddOn\*"; DestDir: "{app}\AddOn"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#Stage}\runtime\*"; DestDir: "{app}\runtime"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#Stage}\Commands\*"; DestDir: "{app}\Commands"; Flags: onlyifdoesntexist uninsneveruninstall recursesubdirs createallsubdirs
Source: "{#Stage}\Prerequisites\vcredist.exe"; Flags: dontcopy
#if FileExists(Stage + "\Prerequisites\desktop8.exe")
Source: "{#Stage}\Prerequisites\desktop8.exe"; Flags: dontcopy
Source: "{#Stage}\Prerequisites\desktop9.exe"; Flags: dontcopy
#endif

[Code]
#include "Registration.iss"
var
  PrerequisiteRestart: Boolean;

function ArchicadRunning: Boolean;
var
  Services, Processes: Variant;
begin
  { Query all versions; never terminate a user's application. }
  Services := CreateOleObject('WbemScripting.SWbemLocator');
  Services := Services.ConnectServer('', 'root\CIMV2');
  Processes := Services.ExecQuery('SELECT ProcessId FROM Win32_Process WHERE Name LIKE ''Archicad%.exe''');
  Result := Processes.Count > 0;
end;

function HasArchicad29: Boolean;
var
  Keys: TArrayOfString;
  I: Integer;
  Name, Location: String;
begin
  Result := False;
  if RegGetSubkeyNames(HKLM64, 'Software\Microsoft\Windows\CurrentVersion\Uninstall', Keys) then
    for I := 0 to GetArrayLength(Keys) - 1 do
      if RegQueryStringValue(HKLM64, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\' + Keys[I],
          'DisplayName', Name) and (Pos('ARCHICAD 29', Uppercase(Name)) = 1) then
        if RegQueryStringValue(HKLM64, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\' + Keys[I],
            'InstallLocation', Location) and FileExists(AddBackslash(Location) + 'Archicad.exe') then
          Result := True;
end;

function InitializeSetup: Boolean;
begin
  Result := False;
  if not HasArchicad29 then begin
    MsgBox('Install Archicad 29 before installing Tapioca.', mbError, MB_OK);
    exit;
  end;
  if not FindProfiles then begin
    MsgBox('Start Archicad 29 once, close it, then run this installer again. No Archicad 29 user profile exists yet.',
      mbInformation, MB_OK);
    exit;
  end;
  Result := True;
end;

function InstallPrerequisite(Name: String): String;
var
  Code: Integer;
begin
  Result := '';
  Code := 0;
  ExtractTemporaryFile(Name + '.exe');
  if not ShellExec('runas', ExpandConstant('{tmp}\') + Name + '.exe',
      '/install /quiet /norestart', '', SW_SHOW, ewWaitUntilTerminated, Code) then
    Result := 'Could not start ' + Name + '. Allow the Windows administrator prompt and retry.'
  else if (Code <> 0) and (Code <> 1638) and (Code <> 3010) then
    Result := Name + ' failed (exit ' + IntToStr(Code) + '). See the prerequisite installation log.';
  if Code = 3010 then
    PrerequisiteRestart := True;
end;

function NeedRestart: Boolean;
begin
  Result := PrerequisiteRestart;
end;

function NeedsVC: Boolean;
var
  Installed, Major, Minor, Build: Cardinal;
  Key: String;
begin
  Key := 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64';
  Result := True;
  if RegQueryDWordValue(HKLM64, Key, 'Installed', Installed) and (Installed = 1) and
     RegQueryDWordValue(HKLM64, Key, 'Major', Major) and
     RegQueryDWordValue(HKLM64, Key, 'Minor', Minor) and
     RegQueryDWordValue(HKLM64, Key, 'Bld', Build) then
    Result := (Major < 14) or ((Major = 14) and
      ((Minor < 44) or ((Minor = 44) and (Build < 35211))));
end;

function HasDesktop(Major: String): Boolean;
var
  Values: TArrayOfString;
  I: Integer;
begin
  Result := False;
  if RegGetValueNames(HKLM64,
      'SOFTWARE\dotnet\Setup\InstalledVersions\x64\sharedfx\Microsoft.WindowsDesktop.App', Values) then
    for I := 0 to GetArrayLength(Values) - 1 do
      if Pos(Major + '.', Values[I]) = 1 then
        Result := True;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if ArchicadRunning then begin
    Result := 'Close every Archicad session, then click Retry.';
    exit;
  end;
  if CompareText(ExpandConstant('{app}'), ExpandConstant('{localappdata}\Tapioca')) <> 0 then begin
    Result := 'Tapioca must be installed in ' + ExpandConstant('{localappdata}\Tapioca') +
      ' so Archicad can locate its private runtime.';
    exit;
  end;
  if DirExists(ExpandConstant('{app}\runtime')) and
     not FileExists(ExpandConstant('{app}\runtime\.tapioca-managed')) then begin
    Result := 'An existing developer/custom Python runtime is present. Back it up and move it out of ' +
      ExpandConstant('{app}\runtime') + ' before installing this managed offline runtime.';
    exit;
  end;
  if DirExists(ExpandConstant('{app}\AddOn')) and
     not FileExists(ExpandConstant('{app}\AddOn\release.json')) then begin
    Result := 'An unrecognized AddOn directory exists. Move it aside before installing Tapioca.';
    exit;
  end;
  if NeedsVC then begin
    Result := InstallPrerequisite('vcredist');
    if Result <> '' then exit;
  end;
#if FileExists(Stage + "\Prerequisites\desktop8.exe")
  if not HasDesktop('8') then begin
    Result := InstallPrerequisite('desktop8');
    if Result <> '' then exit;
  end;
  if not HasDesktop('9') then
    Result := InstallPrerequisite('desktop9');
#endif
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    RegisterAddon(False);
  if CurStep = ssDone then begin
    ForceDirectories(ExpandConstant('{app}\logs'));
    FileCopy(ExpandConstant('{log}'), ExpandConstant('{app}\logs\install.log'), False);
  end;
end;

function InitializeUninstall: Boolean;
begin
  Result := not ArchicadRunning;
  if not Result then
    MsgBox('Close every Archicad session before uninstalling Tapioca.', mbError, MB_OK);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then begin
    FindProfiles;
    RegisterAddon(True);
  end;
end;
