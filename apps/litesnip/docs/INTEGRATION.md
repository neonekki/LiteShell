# Toolkit integration contract

This document, together with `SETTINGS.md`, is everything another program ("Toolkit" below) needs to control LiteSnip and the LiteShell suite. It uses four things:

1. A registry key that says what is installed.
2. `settings.ini`, which Toolkit reads and writes directly.
3. Window messages to Lited, the running supervisor.
4. The installer and uninstaller command lines.

Numbers in this document are a public contract. They are never renumbered. New ones are only added.

With 1.0.0-beta.1 the names changed, because the suite was called NeonTools before: the registry key, the window classes, the message names, the settings folders and the file names below are new. The numbers stayed.

## 1. Detection

The installer writes this key in the 64-bit registry view. From a 32-bit or AnyCPU process, open it with `RegistryView.Registry64`.

```
HKEY_LOCAL_MACHINE\Software\LiteShell
    InstallDir   REG_SZ   the install folder, no trailing backslash
    Version      REG_SZ   the suite's version, for example "1.0.0-beta.1"
    LiteSnip     REG_SZ   LiteSnip's version; missing when LiteSnip was left out
```

LiteSnip is installed when the `LiteSnip` value exists. `installer/README.md` lists every value. The running version can differ during an update: ask it with GET_VERSION (section 3).

## 2. Settings

| Item | Value |
|---|---|
| Path | `Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData) + "\LiteSnip\settings.ini"` |
| Encoding | UTF-8. Keep a BOM if the file has one. Write without one if it has none |
| Missing file | Treat as all defaults. Lited creates it on its next start or RELOAD |
| Schema | `[meta] schema_version`. If it is above the version Toolkit knows, show a message and edit nothing |
| Every key, default and range | `docs/SETTINGS.md` |
| Other files in that folder | `state.ini` (LiteSnip's memory between captures) and `litesnip.log`. Not settings: do not show or edit them |

Rules for writing:

1. Read the file, change only the lines of the keys you edit, write it back. Keep comments, blank lines, unknown keys and unknown sections exactly as they were. LiteSnip's own writer does the same.
2. To add a key, put it after the last key of its section. To add a section, append it at the end of the file.
3. Write to `settings.ini.tmp` in the same folder, then replace `settings.ini` with it (`File.Replace`, or `File.Move` with overwrite). A reader then never sees half a file.
4. Values must not contain line breaks, and must not contain a `;` right after a space or tab, because that starts a comment.
5. After writing, send RELOAD. Capture settings apply at the next capture even without it. Hotkey, enabled and log level need RELOAD.
6. After RELOAD, read GET_STATUS. If `SETTINGS_WARNING` is set and the error is 4, a value was invalid: Lited has shown a notification naming the first invalid key.

## 3. Control channel

Lited owns one hidden top-level window.

| Item | Value |
|---|---|
| Window class | `LiteShell.Lited` |
| Window title | `LiteShell` |
| Message | `RegisterWindowMessage("LiteSnip.Command")` |
| How to send | `SendMessageTimeout(hwnd, msg, (IntPtr)command, lParam, SMTO_ABORTIFHUNG, 5000, out result)`. `lParam` is zero, except for commands 14 and 18 |
| Result | The return value (`result`) |
| Alternative | `WM_COPYDATA` (0x004A) with `dwData = command`. `lpData` is ignored, so 14 opens the first page and 18 stops watching. Same result |

Lited not running: `FindWindow` returns zero.

Lited answers before it starts, stops or waits for another program. An answer of 1 means it took the command, not that the program is running: read GET_STATUS, or use WATCH.

### Commands

| Value | Name | What it does | Returns |
|---|---|---|---|
| 1 | RELOAD | Re-reads settings.ini, re-arms the hotkey, adds or removes the Run entry, updates the tray icon | 1 |
| 2 | ENABLE | Writes `[general] enabled=true` to settings.ini and arms the hotkey | 1 |
| 3 | DISABLE | Writes `[general] enabled=false` to settings.ini and disarms the hotkey | 1 |
| 4 | GET_STATUS | Nothing | Status value, see below |
| 5 | QUIT | Stops the whole suite: closes LiteStart, removes the hotkey and the tray icon, exits. LiteBar's look stays. DISABLE turns off LiteSnip alone | 1, sent before the window closes |
| 6 | CAPTURE | Starts a capture, as the hotkey does. It shows the screen as it is, so hide your own window first. Nothing happens while a capture is open | 1, or 0 when LiteSnip is off or not installed |
| 7 | GET_VERSION | Nothing | `(major << 16) \| (minor << 8) \| patch`, so 1.0.0 is `0x010000`. A suffix such as `-beta.1` is not in it |
| 8 | START_ON | Turns LiteStart on. It asks for admin rights | 1 |
| 9 | START_OFF | Turns LiteStart off. It asks for admin rights | 1 |
| 10 | START_SETTINGS | Opens the Hub at its Start page. The same as OPEN_HUB with 2 | 1 |
| 11 | TASKBAR_ON | Turns LiteBar on and applies its look | 1 |
| 12 | TASKBAR_OFF | Turns LiteBar off and brings Windows' own look back at once | 1 |
| 13 | TASKBAR_APPLY | Applies LiteBar's settings again, when it is on | 1 |
| 14 | OPEN_HUB | Opens the Hub, or brings an open one to the front. `lParam` is the page: 0 home, 1 appearance, 2 Start, 3 taskbar, 4 screenshots, 5 system. Any other number opens home | 1 |
| 15 | APPEARANCE | `%APPDATA%\LiteShell\settings.ini`, the look all programs share, changed: Lited, LiteStart and LiteBar read it again. LiteSnip reads it at each capture | 1 |
| 16 | START_RELOAD | LiteStart reads its settings.ini again | 1, or 0 when LiteStart is not running |
| 17 | START_RESET_USED | LiteStart forgets its most used list | 1, or 0 when LiteStart is not running |
| 18 | WATCH | `lParam` is a window: Lited tells it when the status changes, see below. 0 stops it | 1 |
| 100 | (internal) | Sent by a second `LiteShell.exe` start. Not for Toolkit | 1 |
| 101 | (internal) | `WM_COPYDATA` only, from LiteSnip.exe: shows its error as a tray notification. Not for Toolkit | 1 |
| other | | Nothing | 0 |

Before CAPTURE, OPEN_HUB and START_SETTINGS, call `AllowSetForegroundWindow` with Lited's process id. Without it Windows may keep the keyboard on your window, or leave the Hub behind it.

ENABLE and DISABLE write the file, so the state survives a restart. If the file cannot be written, the change still applies until Lited restarts, and GET_STATUS reports error 6.

### Status value (GET_STATUS)

Bits 0 to 15 are flags. Bits 16 to 31 are the last error code.

| Bit | Value | Name | Meaning |
|---|---|---|---|
| 0 | `0x0001` | RUNNING | Always set when Lited answers |
| 1 | `0x0002` | ENABLED | `[general] enabled` is true |
| 2 | `0x0004` | HOTKEY_ACTIVE | A hotkey press starts a capture |
| 3 | `0x0008` | TAKEOVER_ACTIVE | Win+Shift+S is taken from Windows: LiteStart's DLL in Explorer hands it over, or Lited has a keyboard hook |
| 4 | `0x0010` | SETTINGS_WARNING | settings.ini was unreadable, invalid in places, or newer than this build |
| 5 | `0x0020` | STARTUP_REGISTERED | The `LiteShell` Run value exists under HKLM or HKCU |
| 6 | `0x0040` | START_ENABLED | LiteStart is on |
| 7 | `0x0080` | START_RUNNING | Lited's LiteStart child is running |
| 8 | `0x0100` | TASKBAR_ENABLED | LiteBar is on |

`ENABLED` set with `HOTKEY_ACTIVE` clear means the hotkey could not be armed. The error code says why.

`START_ENABLED` set with `START_RUNNING` clear means LiteStart is starting, or it closed by itself: Lited starts it again up to three times in half an hour, then stops and tells the user. START_ON starts it again.

### Status changes (WATCH)

Lited posts `RegisterWindowMessage("LiteShell.Changed")` to the window, with the status value as `wParam`, each time that value changes. Nothing has to poll.

- Send WATCH first, then GET_STATUS. WATCH itself posts nothing.
- One window at a time: a second WATCH replaces the first. Lited forgets the window when it is gone.
- A Lited that was restarted knows no window: send WATCH again.

### Error codes (status bits 16 to 31)

The code describes the most recent problem since the last RELOAD, ENABLE, DISABLE or start. 0 means none.

| Code | Name | Meaning | What Toolkit can tell the user |
|---|---|---|---|
| 0 | NONE | | |
| 1 | HOTKEY_TAKEN | RegisterHotKey failed: Windows or another program owns the combo | Pick another hotkey, close the other program, or turn on the Win+Shift+S takeover |
| 2 | HOOK_FAILED | The keyboard hook could not be installed | Restart LiteSnip |
| 3 | SETTINGS_UNREADABLE | settings.ini exists but could not be read, or is not UTF-8. Defaults are in use | Repair or delete the file |
| 4 | SETTINGS_INVALID | Some values were invalid and use defaults | Check the values against SETTINGS.md |
| 5 | SETTINGS_NEWER | `schema_version` is newer than this LiteSnip | Update LiteSnip |
| 6 | SETTINGS_WRITE | settings.ini or its folder could not be written | Check folder permissions |
| 7 | STARTUP_KEY | The Run entry could not be added or removed | |
| 8 | SPAWN_FAILED | LiteSnip.exe could not be started | Reinstall LiteSnip |
| 9 | CAPTURE_CRASHED | LiteSnip.exe ended with a crash code (0xC0000000 and above, which includes uncaught C++ exceptions); that screenshot is lost | Report it with litesnip.log |

### Messages between the suite's own programs

Not for Toolkit, but fixed all the same.

| Name | Kind | Meaning |
|---|---|---|
| `LiteShell.Hub.Page` | Registered message, Lited to the Hub's window | `wParam` is the page to show, numbered as in OPEN_HUB. The Hub's command line takes the same: `--page start` or `--page 2` |
| `LiteStart.Command` | Registered message, Lited to the window of class `LiteStart.Menu` | `wParam`: 1 turn off and exit, 3 read the settings again, 4 forget the most used list |
| `LiteBar.State` | Property on `Shell_TrayWnd`, set by LiteBar's DLL. Read it with `GetProp` | 0 or missing: Windows' own look. 1 applied. 2 applied, but part of it is not supported on this Windows build. 3 the look needs an Explorer restart |
| `LiteStart.SnipKey` | Property on `Shell_TrayWnd`, set by LiteStart's DLL | It can hand Win+Shift+S to Lited |
| `LiteShell.TakesSnip` | Property on Lited's window | Lited wants Win+Shift+S |
| `LiteShell.SnipKey` | Registered message, LiteStart's DLL to Lited | `wParam` 1: Win+Shift+S was pressed. 0: the DLL came or went |

### C# example

```csharp
using System;
using System.Runtime.InteropServices;

static class LiteSnip
{
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern uint RegisterWindowMessage(string name);
    [DllImport("user32.dll")]
    static extern IntPtr SendMessageTimeout(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam,
                                            uint flags, uint timeoutMs, out IntPtr result);

    const uint SMTO_ABORTIFHUNG = 0x0002;
    static readonly uint CommandMessage = RegisterWindowMessage("LiteSnip.Command");

    public enum Command { Reload = 1, Enable = 2, Disable = 3, GetStatus = 4, Quit = 5, Capture = 6, GetVersion = 7 }

    [Flags]
    public enum Status { Running = 0x1, Enabled = 0x2, HotkeyActive = 0x4, TakeoverActive = 0x8,
                         SettingsWarning = 0x10, StartupRegistered = 0x20 }

    /// <summary>Returns the command result, or null when Lited is not running or it does not answer.</summary>
    public static long? Send(Command cmd)
    {
        IntPtr hwnd = FindWindow("LiteShell.Lited", null);
        if (hwnd == IntPtr.Zero) return null;
        IntPtr result;
        if (SendMessageTimeout(hwnd, CommandMessage, (IntPtr)(int)cmd, IntPtr.Zero,
                               SMTO_ABORTIFHUNG, 5000, out result) == IntPtr.Zero) return null;
        return result.ToInt64();
    }

    public static (Status flags, int error)? GetStatus()
    {
        long? v = Send(Command.GetStatus);
        if (v == null) return null;
        return ((Status)(v.Value & 0xFFFF), (int)((v.Value >> 16) & 0xFFFF));
    }
}
```

## 4. Process control

| Task | How |
|---|---|
| Is it running? | `FindWindow("LiteShell.Lited", null) != IntPtr.Zero` |
| Start | Run `<InstallDir>\LiteShell.exe` with no arguments, as the normal user |
| Quit | Send QUIT, or run `LiteShell.exe --quit`: it waits up to 5 s. Exit code 0 when it is gone, 1 when it still runs |
| Restart | Quit, wait for the process to exit, start |
| Start twice | The second process exits at once, and the running one shows "already running". A click on that opens the Hub |

Lited must run as the normal user. An elevated Lited would run its captures elevated too. An elevated Toolkit starts it through the shell: `explorer.exe "<InstallDir>\LiteShell.exe"`. Messages reach Lited from elevated and normal programs.

## 5. Install, update, uninstall

`LiteShellSetup.exe` installs the suite, and LiteSnip is its component `litesnip`. The silent switches, exit codes and the uninstaller are in `installer/README.md`. Win+Shift+S is taken from Windows only while Lited runs, so an uninstall has nothing to undo.

## 6. Versions

| Item | Rule |
|---|---|
| `Version` | Semantic versioning: MAJOR.MINOR.PATCH |
| `[meta] schema_version` | Rises only on a breaking settings change: a key renamed, removed, or given a new meaning. New keys do not raise it |
| Command and status numbers | Never change meaning. New commands, flags and error codes take new numbers |
| Toolkit seeing a newer `[meta] schema_version` | Show "Update Toolkit to edit these settings" and keep the tab read-only |
