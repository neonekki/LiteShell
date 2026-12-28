# LiteShell installer

`LiteShellSetup.exe` is an Inno Setup installer (`LiteShell.iss`). The root `build.cmd` builds it, with everything it packs. To pack again without building the apps: `installer\build.cmd` (the helper and the tests), then `installer\build.ps1 -Dist out\LiteShell`. It needs Inno Setup 6.7 or newer and the Visual Studio C++ tools.

| File | What it does |
|---|---|
| `LiteShell.iss` | The setup: pages, files, registry, steps |
| `helper.cpp` | `LiteShellSetupHelper.exe`: stops LiteShell, takes its DLLs out of explorer, removes NeonTools, starts programs as the signed-in user |
| `version.h` | The version of the whole suite |
| `images\` | The wizard's pictures; `make_images.py` draws them from the icon |
| `tests\setup_test.cpp` | Console test of the helper, the updater's version and checksum rules, and `defaults.ini` |

## What it installs

Windows 11 22H2 or newer, x64. Lited (tray icon, hotkeys) and the Hub are always installed, in the root and `Hub\` of `C:\Program Files\LiteShell`. The apps can be left out:

| Component | Folder |
|---|---|
| `litestart` | `LiteStart\` |
| `litebar` | `LiteBar\` |
| `litesnip` | `LiteSnip\` |

The chosen apps start out turned on for every user: setup writes `defaults.ini`, and Lited copies that choice into a user's settings the first time it runs for them. A user's later on/off choice in the Hub wins. An app left out shows "Not installed" in the Hub. Leaving an app out of an update removes it.

Tasks:
- `autostart` (on by default) adds the `LiteShell` value under `HKLM\...\Run`, so Lited starts at every sign-in. With LiteStart in a first install, setup also blocks Windows' own Start host from the next restart (`LiteStart -stock defer`), so no user sees an admin prompt for LiteStart.
- `desktopicon` (off by default) puts a LiteShell Hub shortcut on the desktop.

## Coming from NeonTools

LiteShell was called NeonTools until 0.11.1. When NeonTools is installed, setup runs its uninstaller first and waits up to a minute for it. That stops the old programs, takes their hook out of explorer and removes their sign-in entries. The app and task choices of NeonTools are taken over unless `/COMPONENTS`, `/TASKS` or `/MERGETASKS` is given. `%APPDATA%\NeonStart` and the other old settings stay: LiteStart reads the pins there. When the old taskbar DLL is still in explorer, setup asks for a restart.

The updater of NeonTools 0.11.1 looks for a release asset called `NeonToolsSetup.exe`, so each release has the setup under both names.

## Silent install, for an AME playbook or a script

```
LiteShellSetup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
LiteShellSetup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /COMPONENTS="litestart,litesnip"
LiteShellSetup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /TASKS="autostart,desktopicon" /DIR="D:\LiteShell" /LOG="C:\Windows\Temp\LiteShell.log"
"C:\Program Files\LiteShell\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
```

- `/COMPONENTS` lists the apps. Without it a first install gets all three, and an update keeps the earlier choice.
- `/TASKS` replaces the default task list; `/MERGETASKS="!autostart"` takes one task out and keeps the rest.
- Always pass `/NORESTART`: without it a silent install restarts Windows by itself when a restart is needed.
- Exit codes are Inno Setup's: 0 done, 2 cancelled, 1 and 3 to 8 failed. Details are in the `/LOG` file and in `%TEMP%\LiteShellSetup.log` (the helper's own log).
- A restart is needed when explorer did not let go of a DLL that changed. Until that restart the key `RebootRequired` below exists. AME playbooks restart at the end anyway.
- An uninstall removes only what setup wrote, also from a folder that has other files. A silent one keeps users' settings, an interactive one asks.
- Setup may run as SYSTEM or TrustedInstaller. It then starts nothing, and Lited starts at the next sign-in through `autostart`. Run as an admin user, it starts Lited for that user right away (interactive installs and updates only).

## Reading what is installed (Toolkit)

`HKLM\Software\LiteShell`:

| Value | Example |
|---|---|
| `Version` | `1.0.0-beta.1`, the whole suite |
| `InstallDir` | `C:\Program Files\LiteShell` |
| `Components` | `litestart,litebar,litesnip` |
| `LiteStart`, `LiteBar`, `LiteSnip` | the version again; an app that was left out has no value |

The subkey `RebootRequired` exists while a restart is needed to finish. Windows drops it at the restart.

```powershell
Get-ItemProperty 'HKLM:\Software\LiteShell' -ErrorAction SilentlyContinue
Test-Path 'HKLM:\Software\LiteShell\RebootRequired'
```

The Apps & Features entry is `HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\{4FDD76BD-F183-4315-BD50-C79DB0495FDC}_is1`.
