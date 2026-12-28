# Toolkit integration contract

This document, together with `SETTINGS.md`, is everything another program ("Toolkit" below) needs to control LiteSnip and the LiteShell suite. It uses four things:

1. A registry key that says what is installed.
2. `settings.ini`, which Toolkit reads and writes directly.
3. Window messages to Lited, the running supervisor.
4. The installer and uninstaller command lines.

Numbers in this document are a public contract. They are never renumbered. New ones are only added.

## 1. Detection

The installer writes this key in the 64-bit registry view. From a 32-bit or AnyCPU process, open it with `RegistryView.Registry64`.

```
HKEY_LOCAL_MACHINE\Software\LiteShell
    InstallDir   REG_SZ   the install folder, no trailing backslash
    Version      REG_SZ   the suite's version, for example "0.5.0"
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
| How to send | `SendMessageTimeout(hwnd, msg, (IntPtr)command, IntPtr.Zero, SMTO_ABORTIFHUNG, 5000, out result)` |
| Result | The return value (`result`) |
| Alternative | `WM_COPYDATA` (0x004A) with `dwData = command`. `lpData` is ignored in v1. Same result |

Lited not running: `FindWindow` returns zero.

### Commands

| Value | Name | What it does | Returns |
|---|---|---|---|
| 1 | RELOAD | Re-reads settings.ini, re-arms the hotkey, adds or removes the Run entry, updates the tray icon | 1 |
| 2 | ENABLE | Writes `[general] enabled=true` to settings.ini and arms the hotkey | 1 |
| 3 | DISABLE | Writes `[general] enabled=false` to settings.ini and disarms the hotkey | 1 |
| 4 | GET_STATUS | Nothing | Status value, see below |
| 5 | QUIT | Stops the whole suite: closes LiteStart, removes the hotkey and the tray icon, exits. DISABLE turns off LiteSnip alone | 1, sent before the window closes |
| 6 | CAPTURE | Reserved, not in v1 | 0 |
| 7 | GET_VERSION | Nothing | `(major << 16) \| (minor << 8) \| patch`, so 0.1.0 is `0x000100` |
| 8 | START_ON | Turns LiteStart on. It asks for admin rights | 1 |
| 9 | START_OFF | Turns LiteStart off. It asks for admin rights | 1 |
| 10 | START_SETTINGS | Opens LiteStart's settings page | 1, or 0 when LiteStart is not running |
| 11 | TASKBAR_ON | Turns LiteBar on and applies its look | 1 |
| 12 | TASKBAR_OFF | Turns LiteBar off. The look stays until Explorer restarts | 1 |
| 13 | TASKBAR_APPLY | Applies LiteBar's settings again, when it is on | 1 |
| 100 | (internal) | Sent by a second `LiteShell.exe` start. Not for Toolkit | 1 |
| 101 | (internal) | `WM_COPYDATA` only, from LiteSnip.exe: shows its error as a tray notification. Not for Toolkit | 1 |
| other | | Nothing | 0 |

ENABLE and DISABLE write the file, so the state survives a restart. If the file cannot be written, the change still applies until Lited restarts, and GET_STATUS reports error 6.

### Status value (GET_STATUS)

Bits 0 to 15 are flags. Bits 16 to 31 are the last error code.

| Bit | Value | Name | Meaning |
|---|---|---|---|
| 0 | `0x0001` | RUNNING | Always set when Lited answers |
| 1 | `0x0002` | ENABLED | `[general] enabled` is true |
| 2 | `0x0004` | HOTKEY_ACTIVE | A hotkey press starts a capture |
| 3 | `0x0008` | TAKEOVER_ACTIVE | The Win+Shift+S keyboard hook is installed |
| 4 | `0x0010` | SETTINGS_WARNING | settings.ini was unreadable, invalid in places, or newer than this build |
| 5 | `0x0020` | STARTUP_REGISTERED | The `LiteShell` Run value exists under HKLM or HKCU |
| 6 | `0x0040` | START_ENABLED | LiteStart is on |
| 7 | `0x0080` | START_RUNNING | Lited's LiteStart child is running |
| 8 | `0x0100` | TASKBAR_ENABLED | LiteBar is on |

`ENABLED` set with `HOTKEY_ACTIVE` clear means the hotkey could not be armed. The error code says why.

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
| 9 | CAPTURE_CRASHED | LiteSnip.exe ended with a crash code (0xC0000000 to 0xCFFFFFFF); that screenshot is lost | Report it with litesnip.log |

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

    public enum Command { Reload = 1, Enable = 2, Disable = 3, GetStatus = 4, Quit = 5, GetVersion = 7 }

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
| Start twice | The second process exits at once, and the running one shows "already running" |

Lited must run as the normal user. An elevated Lited would run its captures elevated too. An elevated Toolkit starts it through the shell: `explorer.exe "<InstallDir>\LiteShell.exe"`. Messages reach Lited from elevated and normal programs.

## 5. Install, update, uninstall

`LiteShellSetup.exe` installs the suite, and LiteSnip is its component `litesnip`. The silent switches, exit codes and the uninstaller are in `installer/README.md`. The Win+Shift+S takeover is a keyboard hook that exists only while Lited runs, so an uninstall has nothing to undo.

## 6. Versions

| Item | Rule |
|---|---|
| `Version` | Semantic versioning: MAJOR.MINOR.PATCH |
| `[meta] schema_version` | Rises only on a breaking settings change: a key renamed, removed, or given a new meaning. New keys do not raise it |
| Command and status numbers | Never change meaning. New commands, flags and error codes take new numbers |
| Toolkit seeing a newer `[meta] schema_version` | Show "Update Toolkit to edit these settings" and keep the tab read-only |
