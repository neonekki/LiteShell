<p align="center">
  <img src="docs/images/liteshell.png" alt="LiteShell logo" width="112">
</p>

<h1 align="center">LiteShell</h1>

**Small, fast Windows 11 tools that live in one tray icon.**
A Start and search menu, a screenshot tool and a taskbar styler, all managed from one settings app.

> [!WARNING]
> **Beta software (`1.0.0-beta.1`).** LiteShell (formerly NeonTools) hooks into `explorer.exe` for Start and taskbar styling, so test on a machine you can restart, and keep a restore point.

## What is in it

| App | What it does |
|---|---|
| **LiteStart** | Replaces the Windows 11 Start menu and search. Unified pinned apps and folders, most used and recent lists, A-Z letter jump grid, two-column app/window/file/settings/command search with previews and calculator, Classic and Bar layouts, Acrylic/Mica/Mica Alt/solid and OLED black. Releases graphics memory 30 s after closing. No dependency on WSearch or StartMenuExperienceHost |
| **LiteSnip** | Replaces Win+Shift+S. Press the hotkey, pick a region, window or screen, mark it up (editable text, movable selection, irreversible mosaic), copy or save with native Windows notifications. While idle, one waiting process uses under 1 MB |
| **LiteBar** | Styles the Windows 11 taskbar natively inside Explorer: Acrylic, clear, tinted or solid materials, floating bar or split islands, wide or dot app indicators, clock options, crash guard and clean unload. Applies once and exits, costing nothing while idle |
| **LiteShell Hub** | Native Windows 11 WinUI 3 settings window with live desktop/app previews, shared Appearance controls, per-app pages generated from `settings.schema.json`, search across all settings, and on-open update checks |
| **Lited** | The supervisor, a tiny resident process. Owns the Windows 11 tray menu, the autostart entry and the LiteSnip hotkey, runs LiteStart as its child and re-applies LiteBar after Explorer restarts |

## LiteStart layouts

Two layouts, chosen in LiteShell Hub (`layout=classic|bar` in `settings.ini`). Classic is the default.

- **Classic**: 664 x 720 Windows 11 Start surface with a search pill, content-layer scrolling list (Pinned with drag-to-sort and drag-to-folder, Most used, Recent, A-Z with sticky letter header and jump grid), localized Places with Windows' colored icons, and a 64 px footer with account menu, settings and power.
- **Bar**: opens small (640 x 152) with a seamless search bar and one horizontal shelf of pinned and recent tiles, then grows smoothly to 760 x 560 with two-column search results and a details pane when you type or press Down.

## How it works

```
Lited  (resident, unelevated, hidden window)
  |- tray icon, one Run value ("LiteShell")
  |- LiteSnip's capture hotkey
  |- window messages from the Hub
  |- restarts LiteStart if it crashes, re-applies LiteBar after Explorer restarts
  `- children
       LiteStart   loads LiteHook.dll into explorer (Win key, Start button)
       LiteSnip    one waiting process, one per capture
       LiteBar     loads TaskbarLiteTap.dll into explorer (taskbar XAML), then exits
       Hub         when opened
```

- Every LiteShell process is named `LiteShell.exe` and starts under Lited, so Task Manager shows one collapsible **LiteShell (n)** group.
- Each app's on/off switch is `[general] enabled` in its own `settings.ini`. Lited reads those and keeps no list of its own.
- Settings are plain INI files in `%APPDATA%\<App>\settings.ini`. Comments and unknown keys survive a rewrite.
- Only the installer needs admin rights. Everything else runs as the normal user.

The full design is in [docs/PLAN.md](docs/PLAN.md).

## Install

1. Download `LiteShellSetup.exe` and `SHA256SUMS.txt` from the newest [release](https://github.com/neonekki/LiteShell/releases) and compare the hash.
2. Run it. The installer is **not code-signed**, so SmartScreen shows "Windows protected your PC": choose More info, then Run anyway.
3. Pick the apps you want. Open the Hub from the tray icon.

Uninstall Pico (0.4.1 and older) first. LiteShell does not take over its settings.

Silent install and uninstall switches are in [installer/README.md](installer/README.md). Requires Windows 11 22H2 (build 22621) or newer, x64. Windows 10 is no longer supported.

Uninstall from Apps & Features, or run `C:\Program Files\LiteShell\unins000.exe`.

## Build from source

You need Visual Studio 2022 with the C++ x64 tools, CMake and Ninja. The installer also needs Inno Setup 6.7 or newer.

```powershell
.\build.cmd
```

This builds every app, runs LiteStart's self-check and LiteSnip's unit tests, copies the result into `out\LiteShell` and prints `ALL_BUILD_OK`. Run `out\LiteShell\LiteShell.exe` to try the suite without installing. `LiteShell.exe --uninstall` quits it and removes its Run value.

| Folder | Contents |
|---|---|
| `apps/litestart` | Start and search menu |
| `apps/litesnip` | Screenshot tool. Its `docs/INTEGRATION.md` numbers are a public contract |
| `apps/litebar` | Taskbar styling |
| `lited` | The supervisor |
| `hub` | The settings app (WinUI 3, C++/WinRT) |
| `installer` | Inno Setup installer and its helper |
| `libs/litelib` | Shared INI and settings code |
| `docs` | Design and decisions |

## Status and known limits

- Alpha: features and settings are still moving, and settings keys can change between releases.
- Tested on Windows 11 build 26300 and on stock Windows 11. Other builds may behave differently, especially LiteStart's Start button handling.
- The Hub looks for a new release on GitHub each time it opens and offers to install it. 0.6.2 and older cannot find updates: install 0.7.0 by hand once.
- Never close or kill Explorer's "Critical Error" dialog by hand. Windows may sign you out or restart.

## Credits and origin

Created by **[neonekki](https://github.com/neonekki)**.

- **LiteStart began as a fork of [Open-Shell](https://github.com/Open-Shell/Open-Shell-Menu)** (the continuation of Classic Shell by Ivo Beltchev). Its Start hook first used Open-Shell's DLL and was later rewritten. Open-Shell's MIT license is reproduced in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- **LiteBar descends from TaskbarLite**, also by neonekki.
- JSON parsing in LiteStart uses [nlohmann/json](https://github.com/nlohmann/json) (MIT).

## License

[PolyForm Noncommercial 1.0.0](LICENSE): **anyone may use, change and share LiteShell for free, but not for commercial purposes**, and must pass on the license and the `Required Notice` line that credits neonekki. For commercial use, ask neonekki. Third-party parts keep their own licenses, see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
