; LiteShell installer (Inno Setup 6.7 or newer). build.ps1 compiles it; run that, not ISCC by hand.
;
; Silent use, for a playbook or a script:
;   LiteShellSetup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART            all apps, start at sign-in
;   ... /COMPONENTS="litestart,litesnip"                                   only these apps
;   ... /TASKS="autostart,desktopicon"                                     options; "!autostart" leaves one out
;   ... /DIR="D:\Tools\LiteShell" /LOG="C:\Logs\LiteShell.log"
;   "C:\Program Files\LiteShell\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
; Exit codes are Inno Setup's: 0 done, 1 or 3 to 8 failed, 2 cancelled. While a restart is still needed (a DLL
; explorer holds), the key HKLM\Software\LiteShell\RebootRequired exists; /NORESTART stops Setup from restarting.

; ---- values build.ps1 passes with /D; the defaults let the script compile on its own for a quick look ----
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef FileVersion
  #define FileVersion "0.0.0.0"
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
; SHA256 of the two DLLs explorer loads. An unchanged one stays where it is.
#ifndef HookHash
  #define HookHash ""
#endif
#ifndef TapHash
  #define TapHash ""
#endif

#define InfoKey "Software\LiteShell"

[Setup]
; One fixed AppId: one Apps & Features entry, and every version updates the one before it in place.
; NeonTools, the name until 0.11.1, had its own: setup uninstalls it (PrepareToInstall).
AppId={{4FDD76BD-F183-4315-BD50-C79DB0495FDC}
AppName=LiteShell
AppVersion={#AppVersion}
AppVerName=LiteShell {#AppVersion}
AppPublisher=neonekki
AppCopyright=Copyright (c) 2026 neonekki
VersionInfoVersion={#FileVersion}
VersionInfoTextVersion={#AppVersion}
VersionInfoProductTextVersion={#AppVersion}
VersionInfoDescription=LiteShell Setup
VersionInfoProductName=LiteShell
DefaultDirName={autopf}\LiteShell
; Two questions, the apps and the options. /DIR still chooses another folder.
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
UninstallDisplayName=LiteShell
UninstallDisplayIcon={app}\LiteShell.exe
; Program Files for every user; the apps themselves never run elevated.
PrivilegesRequired=admin
; Not on Arm: the DLLs are x64 and explorer there is not.
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
; Windows 11 22H2
MinVersion=10.0.22621
; Restart Manager would offer to close explorer (it may hold TaskbarLiteTap.dll); the helper's stop step closes
; only LiteShell, and a held DLL is moved aside instead (MoveAsideIfLocked).
CloseApplications=no
RestartApplications=no
WizardStyle=modern dynamic windows11 hidebevels
SetupIconFile=..\apps\litesnip\res\LiteShell.ico
WizardImageFile=images\finish-*.png
WizardSmallImageFile=images\logo-*.png
WizardImageFileDynamicDark=images\finish-*.png
WizardSmallImageFileDynamicDark=images\logo-*.png
Compression=lzma2/ultra64
SolidCompression=yes
OutputDir={#OutputDir}
OutputBaseFilename=LiteShellSetup
SetupLogging=yes

[Messages]
WizardSelectComponents=Choose your apps
SelectComponentsDesc=You can turn each app on or off later in the LiteShell Hub.
SelectComponentsLabel2=Clear an app to leave it out.
WizardSelectTasks=Options
SelectTasksDesc=Choose how you open LiteShell.
SelectTasksLabel2=Select what you want, then select Install.
FinishedHeadingLabel=LiteShell is ready
FinishedLabel=Its icon is next to the clock. Select it to change settings or turn an app off.
FinishedLabelNoIcons=Its icon is next to the clock. Select it to change settings or turn an app off.

[Types]
Name: "custom"; Description: "Choose apps"; Flags: iscustom

; Lited (tray icon, hotkeys, starts the apps) and the Hub (settings) are always installed. The apps chosen here start
; out on for every user (defaults.ini, read by Lited at a user's first run).
[Components]
Name: "litestart"; Description: "LiteStart: the Start menu and search"; Types: custom
Name: "litebar"; Description: "LiteBar: the look of the taskbar"; Types: custom
Name: "litesnip"; Description: "LiteSnip: screenshots with Win+Shift+S"; Types: custom

[Tasks]
Name: "autostart"; Description: "Start LiteShell when anyone signs in"
Name: "desktopicon"; Description: "Put a LiteShell Hub shortcut on the desktop"; Flags: unchecked

; ignoreversion: every build replaces the file; the helper stopped everything that ran from {app} first.
; uninsrestartdelete: a DLL explorer still holds at uninstall goes at the next restart, and its folder with it.
[Files]
Source: "{#HelperExe}"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#HelperExe}"; Flags: dontcopy
Source: "{#SourceDir}\LiteShell.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\Hub\*"; DestDir: "{app}\Hub"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#SourceDir}\LiteStart\LiteShell.exe"; DestDir: "{app}\LiteStart"; Flags: ignoreversion; Components: litestart
Source: "{#SourceDir}\LiteStart\LiteHook.dll"; DestDir: "{app}\LiteStart"; Flags: ignoreversion uninsrestartdelete; Components: litestart; \
  Check: Changed('LiteStart\LiteHook.dll', '{#HookHash}'); BeforeInstall: MoveAsideIfLocked('LiteStart\LiteHook.dll')
Source: "{#SourceDir}\LiteBar\LiteShell.exe"; DestDir: "{app}\LiteBar"; Flags: ignoreversion; Components: litebar
Source: "{#SourceDir}\LiteBar\TaskbarLiteTap.dll"; DestDir: "{app}\LiteBar"; Flags: ignoreversion uninsrestartdelete; Components: litebar; \
  Check: Changed('LiteBar\TaskbarLiteTap.dll', '{#TapHash}'); BeforeInstall: MoveAsideIfLocked('LiteBar\TaskbarLiteTap.dll')
Source: "{#SourceDir}\LiteSnip\LiteShell.exe"; DestDir: "{app}\LiteSnip"; Flags: ignoreversion; Components: litesnip

; An app left out of an update is removed. Only files setup wrote: {app} may hold the user's own.
[InstallDelete]
Type: files; Name: "{app}\LiteStart\LiteShell.exe"; Components: not litestart
Type: files; Name: "{app}\LiteStart\LiteHook.dll"; Components: not litestart; BeforeInstall: MoveAsideIfLocked('LiteStart\LiteHook.dll')
Type: dirifempty; Name: "{app}\LiteStart"; Components: not litestart
Type: files; Name: "{app}\LiteBar\LiteShell.exe"; Components: not litebar
Type: files; Name: "{app}\LiteBar\TaskbarLiteTap.dll"; Components: not litebar; BeforeInstall: MoveAsideIfLocked('LiteBar\TaskbarLiteTap.dll')
Type: dirifempty; Name: "{app}\LiteBar"; Components: not litebar
Type: files; Name: "{app}\LiteSnip\LiteShell.exe"; Components: not litesnip
Type: dirifempty; Name: "{app}\LiteSnip"; Components: not litesnip

; Same AppUserModelID as the Hub's window, so a pinned Hub matches its shortcut.
[Icons]
Name: "{commonprograms}\LiteShell Hub"; Filename: "{app}\Hub\LiteShell.exe"; WorkingDir: "{app}\Hub"; Comment: "LiteShell settings"; AppUserModelID: "LiteShell.Suite"
Name: "{commondesktop}\LiteShell Hub"; Filename: "{app}\Hub\LiteShell.exe"; WorkingDir: "{app}\Hub"; Comment: "LiteShell settings"; AppUserModelID: "LiteShell.Suite"; Tasks: desktopicon

; The apps chosen here, for Lited to turn on at each user's first run.
[INI]
Filename: "{app}\defaults.ini"; Section: "apps"; Key: "litestart"; String: "{code:TrueFalse|litestart}"
Filename: "{app}\defaults.ini"; Section: "apps"; Key: "litebar"; String: "{code:TrueFalse|litebar}"
Filename: "{app}\defaults.ini"; Section: "apps"; Key: "litesnip"; String: "{code:TrueFalse|litesnip}"

[Registry]
; Start Lited at every sign-in. Lited then skips its own per-user Run value (lited/startup.cpp).
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "LiteShell"; ValueData: """{app}\LiteShell.exe"""; Tasks: autostart; Flags: uninsdeletevalue
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "LiteShell"; Tasks: not autostart; Flags: deletevalue
; What is installed, for scripts.
Root: HKLM; Subkey: "{#InfoKey}"; Flags: uninsdeletekey
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Version"; ValueData: "{#AppVersion}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "InstallDir"; ValueData: "{app}"
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "Components"; ValueData: "{code:ComponentList}"
; An app that was left out has no value (apps/litesnip/docs/INTEGRATION.md).
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "LiteStart"; ValueData: "{#AppVersion}"; Components: litestart
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: none; ValueName: "LiteStart"; Components: not litestart; Flags: deletevalue
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "LiteBar"; ValueData: "{#AppVersion}"; Components: litebar
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: none; ValueName: "LiteBar"; Components: not litebar; Flags: deletevalue
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: string; ValueName: "LiteSnip"; ValueData: "{#AppVersion}"; Components: litesnip
Root: HKLM; Subkey: "{#InfoKey}"; ValueType: none; ValueName: "LiteSnip"; Components: not litesnip; Flags: deletevalue

[Run]
; LiteStart blocks Windows' own Start and Search hosts from the next restart, so no user gets an admin prompt
; when LiteStart first starts. Only on a first LiteStart install that starts at sign-in, so a PC is never left
; with the stock menu blocked and nothing to replace it.
Filename: "{app}\LiteStart\LiteShell.exe"; Parameters: "-stock defer"; Flags: runhidden waituntilterminated; \
  Components: litestart; Tasks: autostart; Check: LiteStartIsNew; StatusMsg: "Setting up LiteStart..."
; The Hub, as the signed-in user (never elevated), from the last page of an interactive install.
Filename: "{app}\LiteShellSetupHelper.exe"; Parameters: "open-hub ""{app}"""; Flags: postinstall nowait runhidden skipifsilent; \
  Description: "Open LiteShell Hub"; Check: CanRunAsUser

[UninstallDelete]
; What setup made without [Files]: defaults.ini and DLLs an update moved aside.
Type: files; Name: "{app}\defaults.ini"
Type: files; Name: "{app}\LiteStart\LiteHook.dll.*.old"
Type: files; Name: "{app}\LiteBar\TaskbarLiteTap.dll.*.old"

[Code]
const
  NeonTools = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{132071C2-3540-4ED4-B884-6FC06DDB581A}_is1';

var
  Helper: String;          // LiteShellSetupHelper.exe in {tmp}
  Stopped: String;         // the Lited (or NeonTools' Neond) this setup stopped, or '' when none ran
  NewLiteStart: Boolean;   // LiteStart was not installed before this run
  RestartNeeded: Boolean;  // a file explorer holds goes at the next restart
  TasksTaken: Boolean;     // the options of NeonTools were taken over once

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

function TrueFalse(Component: String): String;
begin
  if WizardIsComponentSelected(Component) then Result := 'true' else Result := 'false';
end;

function ComponentList(Param: String): String;
begin
  Result := WizardSelectedComponents(False);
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

// ---- the wizard ----

// NeonTools' choices, unless the command line has its own. Both lists name what was left out: "neonbar,neonsnip".
procedure InitializeWizard;
var
  Left: String;
begin
  if not RegQueryStringValue(HKLM, NeonTools, 'Inno Setup: Deselected Components', Left) then Exit;
  WizardForm.SelectComponentsLabel.Caption := 'LiteShell replaces NeonTools. Your pins are kept, settings start clean.';
  if (Left = '') or (ExpandConstant('{param:COMPONENTS|-}') <> '-') then Exit;
  StringChangeEx(Left, 'neon', '!lite', True);
  WizardSelectComponents(Left);
end;

procedure CurPageChanged(CurPageID: Integer);
var
  Names: String;
begin
  if CurPageID <> wpSelectTasks then Exit;
  WizardForm.NextButton.Caption := SetupMessage(msgButtonInstall);   // the last question
  if TasksTaken then Exit;
  TasksTaken := True;
  if ExpandConstant('{param:TASKS|-}{param:MERGETASKS|-}') <> '--' then Exit;
  if RegQueryStringValue(HKLM, NeonTools, 'Inno Setup: Selected Tasks', Names) then WizardSelectTasks(Names);
  if RegQueryStringValue(HKLM, NeonTools, 'Inno Setup: Deselected Tasks', Names) and (Names <> '') then begin
    StringChangeEx(Names, ',', ',!', True);
    WizardSelectTasks('!' + Names);
  end;
end;

// ---- install ----

// NeonTools' own uninstaller stops it, takes its hook out of explorer, lifts its block of Windows' Start menu and
// removes its sign-in entries. %APPDATA%\NeonStart stays: LiteStart reads the pins there.
function RemoveNeonTools(App: String): String;
var
  Dir: String;
begin
  Result := '';
  if not RegQueryStringValue(HKLM, NeonTools, 'InstallLocation', Dir) then Exit;
  Dir := AddBackslash(Dir);
  if Pos(Lowercase(Dir), Lowercase(AddBackslash(App))) = 1 then begin
    Result := 'LiteShell cannot go into the folder of NeonTools, because that folder is removed. Choose another folder.';
    Exit;
  end;
  if FindWindowByClassName('NeonTools.Neond') <> 0 then Stopped := Dir + 'NeonTools.exe';
  case RunHelper('remove-neontools') of
    0: ;
    3010: RestartNeeded := True;   // its taskbar DLL is still in explorer, and LiteBar cannot load beside it
  else
    Result := 'NeonTools could not be removed. Uninstall it in Settings, then run this setup again.';
  end;
end;

// Before any file is written: stop LiteShell, and lift LiteStart's block when LiteStart is left out.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  App, Stop: String;
begin
  ExtractTemporaryFile('LiteShellSetupHelper.exe');
  Helper := ExpandConstant('{tmp}\LiteShellSetupHelper.exe');
  App := ExpandConstant('{app}');
  NewLiteStart := not FileExists(App + '\LiteStart\LiteShell.exe');
  Stop := 'stop "' + App + '"';
  if WizardIsComponentSelected('litebar') and not Changed('LiteBar\TaskbarLiteTap.dll', '{#TapHash}') then
    Stop := Stop + ' keep-taskbar';
  if RunHelper(Stop) = 10 then Stopped := App + '\LiteShell.exe';
  if not NewLiteStart and not WizardIsComponentSelected('litestart') then RunHelper('stock-on "' + App + '"');
  Result := RemoveNeonTools(App);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  App: String;
begin
  if CurStep <> ssPostInstall then Exit;
  App := ExpandConstant('{app}');
  if RestartNeeded then RunHelper('restart-needed');
  if not CanRunAsUser then Exit;
  // Lited again after an update, or for the first time after an interactive install (it turns the chosen apps on).
  if (Stopped <> '') or not WizardSilent then RunHelper('run-as-user "' + App + '\LiteShell.exe"');
  Stopped := '';
  if IsUpdate then RunHelper('open-hub "' + App + '"');   // the Hub closed to update itself
end;

// Setup stopped the suite and then did not finish: start it again, or the PC has no Start menu until the next sign-in.
procedure DeinitializeSetup;
begin
  if (Stopped <> '') and FileExists(Stopped) and CanRunAsUser then RunHelper('run-as-user "' + Stopped + '"');
end;

function NeedRestart: Boolean;
begin
  Result := RestartNeeded;
end;

// ---- uninstall ----

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  App: String;
begin
  if CurUninstallStep <> usUninstall then Exit;
  App := ExpandConstant('{app}');
  Helper := ExpandConstant('{tmp}\LiteShellSetupHelper.exe');
  FileCopy(App + '\LiteShellSetupHelper.exe', Helper, False);   // the one in {app} is deleted with the rest
  RunHelper('stop "' + App + '"');
  RunHelper('stock-on "' + App + '"');   // Windows' Start menu works again
  RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'LiteShell');
  RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Classes\AppUserModelId\LiteShell.Suite');   // the sender of its notifications
  // Settings stay in a silent uninstall; otherwise the user decides.
  if UninstallSilent or (TaskDialogMsgBox('Keep your settings?', 'Your pins and settings are there again when you install LiteShell another time.',
      mbConfirmation, MB_YESNO, ['Keep', 'Remove'], 0) <> IDNO) then Exit;
  DelTree(ExpandConstant('{userappdata}\LiteShell'), True, True, True);
  DelTree(ExpandConstant('{userappdata}\LiteStart'), True, True, True);
  DelTree(ExpandConstant('{userappdata}\LiteSnip'), True, True, True);
  DelTree(ExpandConstant('{userappdata}\LiteBar'), True, True, True);
  DelTree(ExpandConstant('{localappdata}\LiteStart'), True, True, True);   // its log
end;
