; LiteShell installer (Inno Setup 6.7 or newer). build.ps1 compiles it; run that, not ISCC by hand.
;
; Silent use, for a playbook or a script:
;   LiteShellSetup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART            all apps, start at sign-in
;   ... /COMPONENTS="litestart,litesnip"                                       only these apps (core is always in)
;   ... /TASKS="autostart,desktopicon"                                       options; "!autostart" leaves one out
;   ... /DIR="D:\Tools\LiteShell" /LOG="C:\Logs\LiteShell.log"
;   "C:\Program Files\LiteShell\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
; Exit codes are Inno Setup's: 0 done, 1 or 3 to 7 failed, 2 cancelled. A restart that is still needed (a DLL
; explorer holds) is HKLM\Software\LiteShell RebootRequired=1; /NORESTART stops Setup from restarting.

; ---- values build.ps1 passes with /D; the defaults let the script compile on its own for a quick look ----
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\out\LiteShell"
#endif
#ifndef HelperExe
  #define HelperExe "build\LiteShellSetupHelper.exe"
#endif
#ifndef OutputDir
  #define OutputDir "..\out"
#endif
; SHA256 of the two DLLs explorer loads. An unchanged one is not touched, so an update needs no restart.
#ifndef HookHash
  #define HookHash ""
#endif
#ifndef TapHash
  #define TapHash ""
#endif

; ---- each app's own version, read from its exe ----
#define LitedVersion GetFileProductVersion(SourceDir + "\LiteShell.exe")
#define HubVersion GetFileProductVersion(SourceDir + "\Hub\LiteShell.exe")
#define StartVersion GetFileProductVersion(SourceDir + "\LiteStart\LiteShell.exe")
#define ShotVersion GetFileProductVersion(SourceDir + "\LiteSnip\LiteShell.exe")
#define TaskbarVersion GetFileProductVersion(SourceDir + "\LiteBar\LiteShell.exe")
#define InfoKey "Software\LiteShell"

[Setup]
; One fixed AppId: one Apps & Features entry, and every version updates the one before it in place.
AppId={{132071C2-3540-4ED4-B884-6FC06DDB581A}
AppName=LiteShell
AppVersion={#AppVersion}
AppVerName=LiteShell {#AppVersion}
AppPublisher=neonekki
AppCopyright=Copyright (c) 2026 neonekki
VersionInfoVersion={#AppVersion}
VersionInfoDescription=LiteShell Setup
VersionInfoProductName=LiteShell
DefaultDirName={autopf}\LiteShell
DisableProgramGroupPage=yes
UninstallDisplayName=LiteShell
UninstallDisplayIcon={app}\LiteShell.exe
; Program Files for every user; the apps themselves never run elevated.
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19041
; Restart Manager would offer to close explorer (it holds TaskbarLiteTap.dll); the helper's stop step closes
; only LiteShell, and a held DLL is moved aside instead (MoveAsideIfLocked).
CloseApplications=no
RestartApplications=no
WizardStyle=modern dynamic
SetupIconFile=..\apps\litesnip\res\LiteShell.ico
Compression=lzma2/ultra64
SolidCompression=yes
OutputDir={#OutputDir}
OutputBaseFilename=LiteShellSetup
SetupLogging=yes

[Types]
Name: "full"; Description: "All LiteShell apps"
Name: "custom"; Description: "Choose apps"; Flags: iscustom

; core: Lited (tray icon, hotkeys, starts the apps) and the Hub (settings). Each app below can be left out;
; the ones chosen start out on for every user (defaults.ini, read by Lited at a user's first run).
[Components]
Name: "core"; Description: "LiteShell: tray icon and the LiteShell Hub (settings)"; Types: full custom; Flags: fixed
Name: "litestart"; Description: "LiteStart: Start and search menu for the Win key and the Start button"; Types: full
Name: "litebar"; Description: "LiteBar: taskbar look (transparency, colors, size)"; Types: full
Name: "litesnip"; Description: "LiteSnip: screenshots with Win+Shift+S or its own hotkey"; Types: full

[Tasks]
Name: "autostart"; Description: "Start LiteShell when anyone signs in"
Name: "desktopicon"; Description: "LiteShell Hub shortcut on the desktop"; Flags: unchecked

; ignoreversion: every build replaces the file; the helper stopped everything that ran from {app} first.
; uninsrestartdelete: a DLL explorer still holds at uninstall goes at the next restart.
[Files]
Source: "{#HelperExe}"; DestDir: "{app}"; Flags: ignoreversion; Components: core
Source: "{#HelperExe}"; Flags: dontcopy
Source: "{#SourceDir}\LiteShell.exe"; DestDir: "{app}"; Flags: ignoreversion; Components: core
Source: "{#SourceDir}\Hub\*"; DestDir: "{app}\Hub"; Flags: ignoreversion recursesubdirs createallsubdirs; Components: core
Source: "{#SourceDir}\LiteStart\LiteShell.exe"; DestDir: "{app}\LiteStart"; Flags: ignoreversion; Components: litestart
Source: "{#SourceDir}\LiteStart\LiteHook.dll"; DestDir: "{app}\LiteStart"; Flags: ignoreversion uninsrestartdelete; Components: litestart; \
  Check: Changed('LiteStart\LiteHook.dll', '{#HookHash}'); BeforeInstall: MoveAsideIfLocked('LiteStart\LiteHook.dll')
Source: "{#SourceDir}\LiteBar\LiteShell.exe"; DestDir: "{app}\LiteBar"; Flags: ignoreversion; Components: litebar
Source: "{#SourceDir}\LiteBar\TaskbarLiteTap.dll"; DestDir: "{app}\LiteBar"; Flags: ignoreversion uninsrestartdelete; Components: litebar; \
  Check: Changed('LiteBar\TaskbarLiteTap.dll', '{#TapHash}'); BeforeInstall: MoveAsideIfLocked('LiteBar\TaskbarLiteTap.dll')
Source: "{#SourceDir}\LiteSnip\LiteShell.exe"; DestDir: "{app}\LiteSnip"; Flags: ignoreversion; Components: litesnip

; An app left out of an update is removed; a DLL explorer holds stays until the next restart.
[InstallDelete]
Type: filesandordirs; Name: "{app}\LiteStart"; Components: not litestart
Type: filesandordirs; Name: "{app}\LiteBar"; Components: not litebar
Type: filesandordirs; Name: "{app}\LiteSnip"; Components: not litesnip

; Same AppUserModelID as the Hub's window, so a pinned Hub matches its shortcut.
[Icons]
Name: "{commonprograms}\LiteShell Hub"; Filename: "{app}\Hub\LiteShell.exe"; WorkingDir: "{app}\Hub"; Comment: "LiteShell settings"; AppUserModelID: "LiteShell.Suite"
Name: "{commondesktop}\LiteShell Hub"; Filename: "{app}\Hub\LiteShell.exe"; WorkingDir: "{app}\Hub"; Comment: "LiteShell settings"; AppUserModelID: "LiteShell.Suite"; Tasks: desktopicon

; The apps chosen here, for Lited to turn on at each user's first run.
[INI]
Filename: "{app}\defaults.ini"; Section: "apps"; Key: "litestart"; String: "{code:OnOff|litestart}"
Filename: "{app}\defaults.ini"; Section: "apps"; Key: "litebar"; String: "{code:OnOff|litebar}"
Filename: "{app}\defaults.ini"; Section: "apps"; Key: "litesnip"; String: "{code:OnOff|litesnip}"

[Registry]
; Start Lited at every sign-in. Lited then skips its own per-user Run value (lited/startup.cpp).
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "LiteShell"; ValueData: """{app}\LiteShell.exe"""; Tasks: autostart; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "LiteShell"; Tasks: not autostart; Flags: deletevalue
; What is installed, for Toolkit and scripts. Versions are each app's own.
Root: HKLM; Subkey: "{#InfoKey}"; Flags: uninsdeletekey
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Version"; ValueData: "{#AppVersion}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "InstallDir"; ValueData: "{app}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Components"; ValueData: "{code:ComponentList}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Lited"; ValueData: "{#LitedVersion}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Hub"; ValueData: "{#HubVersion}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "LiteStart"; ValueData: "{#StartVersion}"; Components: litestart
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: none; ValueName: "LiteStart"; Components: not litestart; Flags: deletevalue
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "LiteBar"; ValueData: "{#TaskbarVersion}"; Components: litebar
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: none; ValueName: "LiteBar"; Components: not litebar; Flags: deletevalue
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "LiteSnip"; ValueData: "{#ShotVersion}"; Components: litesnip
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: none; ValueName: "LiteSnip"; Components: not litesnip; Flags: deletevalue

[Run]
; LiteStart blocks Windows' own Start and Search hosts from the next restart, so no user gets an admin prompt
; when LiteStart first starts. Only on a first LiteStart install that starts at sign-in, so a PC is never left
; with the stock menu blocked and nothing to replace it.
Filename: "{app}\LiteStart\LiteShell.exe"; Parameters: "-stock defer"; Flags: runhidden waituntilterminated; \
  Components: litestart; Tasks: autostart; Check: LiteStartIsNew; StatusMsg: "Setting up LiteStart..."
; The Hub, as the signed-in user (never elevated), from the last page of an interactive install.
Filename: "{app}\LiteShellSetupHelper.exe"; Parameters: "run-as-user ""{app}\Hub\LiteShell.exe"""; Flags: postinstall nowait runhidden skipifsilent; \
  Description: "Open LiteShell Hub"; Check: CanRunAsUser

[UninstallDelete]
; defaults.ini, the helper's log and any *.old DLLs moved aside by an update.
Type: filesandordirs; Name: "{app}"

[Code]
var
  Helper: String;            // LiteShellSetupHelper.exe in {tmp}
  LitedWasRunning: Boolean;   // started again after the install
  NewLiteStart: Boolean;      // LiteStart was not installed before this run
  RestartNeeded: Boolean;    // a file explorer holds goes at the next restart

function IsUpdate: Boolean;  // the Hub's update: /SILENT ... /update
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), '/update') = 0 then Result := True;
end;

// A playbook may run Setup as SYSTEM or TrustedInstaller: then nothing is started, Lited starts at sign-in.
function CanRunAsUser: Boolean;
begin
  Result := CompareText(GetUserNameString, 'SYSTEM') <> 0;
end;

function LiteStartIsNew: Boolean;
begin
  Result := NewLiteStart;
end;

function OnOff(Component: String): String;
begin
  if WizardIsComponentSelected(Component) then Result := 'true' else Result := 'false';   // IniGetBool reads nothing else
end;

function ComponentList(Param: String): String;
begin
  Result := 'core';
  if WizardIsComponentSelected('litestart') then Result := Result + ',litestart';
  if WizardIsComponentSelected('litebar') then Result := Result + ',litebar';
  if WizardIsComponentSelected('litesnip') then Result := Result + ',litesnip';
end;

function RunHelper(Params: String): Integer;
var
  Code: Integer;
begin
  if not Exec(Helper, Params, '', SW_HIDE, ewWaitUntilTerminated, Code) then Code := -1;
  Log(Format('helper %s: %d', [Params, Code]));
  Result := Code;
end;

// False when the file in {app} already has this content: an unchanged DLL in explorer stays where it is.
function Changed(Rel, Hash: String): Boolean;
var
  F: String;
begin
  F := ExpandConstant('{app}\' + Rel);
  Result := True;
  if (Hash <> '') and FileExists(F) then
    try
      Result := CompareText(GetSHA256OfFile(F), Hash) <> 0;
    except
      Result := True;
    end;
end;

// A DLL explorer holds cannot be replaced, but it can be renamed: the new one is written beside it and the
// old one is deleted at the next restart.
procedure MoveAsideIfLocked(Rel: String);
var
  F, Old: String;
begin
  F := ExpandConstant('{app}\' + Rel);
  if not FileExists(F) or DeleteFile(F) then Exit;
  Old := F + '.' + GetDateTimeString('yyyymmddhhnnss', #0, #0) + '.old';
  if RenameFile(F, Old) then begin
    RestartReplace(Old, '');
    Log('in use, moved aside: ' + F);
  end else
    Log('in use and could not be moved aside: ' + F);
  RestartNeeded := True;
end;

function InitializeSetup: Boolean;
var
  V: TWindowsVersion;
begin
  Result := True;
  GetWindowsVersionEx(V);
  if (V.Build < 22000) and not WizardSilent then
    Result := SuppressibleMsgBox('Windows 10 support is experimental: LiteStart and LiteBar are untested there.' + #13#10#13#10 +
      'Install anyway?', mbInformation, MB_OKCANCEL, IDOK) = IDOK;
end;

// Before any file is written: stop LiteShell, and lift LiteStart's block when LiteStart is left out.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  App: String;
begin
  Result := '';
  ExtractTemporaryFile('LiteShellSetupHelper.exe');
  Helper := ExpandConstant('{tmp}\LiteShellSetupHelper.exe');
  App := ExpandConstant('{app}');
  NewLiteStart := not FileExists(App + '\LiteStart\LiteShell.exe');
  LitedWasRunning := RunHelper('stop "' + App + '"') = 10;
  if not NewLiteStart and not WizardIsComponentSelected('litestart') then RunHelper('stock-on "' + App + '"');
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  App: String;
begin
  if CurStep <> ssPostInstall then Exit;
  App := ExpandConstant('{app}');
  RegWriteDWordValue(HKLM, '{#InfoKey}', 'RebootRequired', Ord(RestartNeeded));
  if not CanRunAsUser then Exit;
  // Lited again after an update, or for the first time after an interactive install (it turns the chosen apps on).
  if LitedWasRunning or not WizardSilent then RunHelper('run-as-user "' + App + '\LiteShell.exe"');
  LitedWasRunning := False;
  if IsUpdate then RunHelper('run-as-user "' + App + '\Hub\LiteShell.exe"');   // the Hub closed to update itself
end;

// Setup stopped LiteShell and then did not finish: start it again, or the PC has no Start menu until the next sign-in.
procedure DeinitializeSetup;
begin
  if LitedWasRunning and CanRunAsUser then RunHelper('run-as-user "' + ExpandConstant('{app}') + '\LiteShell.exe"');
end;

function NeedRestart: Boolean;
begin
  Result := RestartNeeded;
end;

// ---- uninstall ----

var
  UninstallRestart: Boolean;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  App, H, AppData: String;
  Code: Integer;
begin
  App := ExpandConstant('{app}');
  H := ExpandConstant('{tmp}\LiteShellSetupHelper.exe');
  if CurUninstallStep = usUninstall then begin
    FileCopy(App + '\LiteShellSetupHelper.exe', H, False);   // the copy in {app} is deleted with the rest
    Exec(H, 'stop "' + App + '"', '', SW_HIDE, ewWaitUntilTerminated, Code);
    Exec(H, 'stock-on "' + App + '"', '', SW_HIDE, ewWaitUntilTerminated, Code);   // Windows' Start menu works again
    RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'LiteShell');
    // Settings stay in a silent uninstall; otherwise the user decides.
    if not UninstallSilent and (MsgBox('Keep your LiteShell settings, in case you install it again?', mbConfirmation, MB_YESNO) = IDNO) then begin
      AppData := ExpandConstant('{userappdata}');
      DelTree(AppData + '\LiteStart', True, True, True);
      DelTree(AppData + '\LiteSnip', True, True, True);
      DelTree(AppData + '\LiteBar', True, True, True);
    end;
  end else if CurUninstallStep = usPostUninstall then begin
    // What explorer still holds (TaskbarLiteTap.dll keeps the taskbar look until then) goes at the next restart.
    if Exec(H, 'deltree "' + App + '"', '', SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 3010) then UninstallRestart := True;
  end;
end;

function UninstallNeedRestart: Boolean;
begin
  Result := UninstallRestart;
end;
