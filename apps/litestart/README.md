# LiteStart

The Start and search menu of [LiteShell](../../README.md). It opens on the Win key and the Start button. The code is in `src/Src/LiteStart`.

| File | What |
|---|---|
| `main.cpp` | Startup and the command line |
| `window.cpp` | The window: messages, keys, mouse, opening, closing, recovery after an error |
| `ui.h` | What the menu's files share: state, controls, and the functions each file gives the others |
| `tokens.h` | Every text style, distance, corner and duration. The colors come from `libs/litelib/appearance.h` |
| `panel.cpp` | The panel: material, border, shadow, its place on the screen |
| `gfx.cpp` | Direct2D, DirectWrite and Composition |
| `motion.cpp` | Plays the motions of `tokens.h` on the compositor |
| `controls.cpp` | Rows, lists, tabs, buttons, the search box, hover and keyboard focus |
| `menus.cpp` | Right-click menus and the power menu |
| `classic.cpp`, `bar.cpp` | The two layouts; the footer is in `classic.cpp` |
| `searchview.cpp` | The search view of both layouts, and what each result can do |
| `pins.cpp` | The list of pins: moving, folders, saving |
| `lists.cpp` | Apps, recent and most used, loaded off the menu's thread, and starting things |
| `a11y.cpp` | Screen readers |
| `hook.cpp` | Putting the hook into explorer, turning LiteStart on and off |
| `search.cpp` | Ranking, calculator, file search, what Enter does, `-selftest` |
| `shell.cpp` | Installed apps, open windows, recent files, launching, power |
| `prefs.cpp` | `settings.ini` and `state.json` in `%APPDATA%\LiteStart` |
| `install.cpp` | Blocking and restoring Windows' own Start and Search hosts, elevation |
| `litehook.cpp` | `LiteHook.dll`, the only part that runs inside explorer |
| `litelog.h` | The log both write: `%LOCALAPPDATA%\LiteStart\litestart.log` |

`src/Src/LiteStart/build.cmd` builds the exe and the DLL. `LiteStart.exe -selftest` returns the number of failed checks, and the root build runs it. The version is in `installer/version.h`; raise `LITEHOOK_VERSION` in `litelog.h` when `litehook.cpp` changes.

## How a press opens the menu

1. LiteStart puts `LiteHook.dll` into explorer's taskbar thread with a `WH_GETMESSAGE` hook. The DLL pins itself, then the injection hook is removed.
2. The Win key: the DLL patches `ShellRegisterHotKey` in twinui, so explorer sends `SC_TASKLIST` to Progman, and the DLL eats that message. Older builds go through the launcher's `ShowStartView`, which it patches too.
3. The Start button: the DLL eats the left click and acts on release.
4. The DLL posts `LiteStart.Toggle` to the menu window. With no menu window it posts `LiteShell.OpenStart` to Lited, which starts LiteStart as its child.

## How search ranks

The scores are in `Search()` in `search.cpp`: whole name, start of the name, start of a later word, initials, one typo. Apps opened from LiteStart (the last 40, in `state.json`) and apps Windows counts as often started get up to 300 points more. Uninstallers, manuals and setup shortcuts lose 250 until their own word is typed. Settings sit just below apps, at most 6 of them. Files come after, newest first, then the web row.

Keys: Up, Down, Page Up and Page Down move, Ctrl+Tab changes the filter, Tab goes to the next part of the menu, Enter opens, Ctrl+K shows what else a result can do, Ctrl+Shift+Enter opens an app as administrator.

## Rules

- Never wait inside explorer. The hook posts one message and returns.
- Call `AllowSetForegroundWindow` before the toggle message, or the menu opens without the keyboard.
- LiteStart loads the DLL with `DONT_RESOLVE_DLL_REFERENCES`: it must never run in LiteStart's own process.
- Never send `WM_CLOSE` to explorer's "Critical Error" dialog. It signs out or restarts the PC.
- Never test the menu with synthetic arrow keys and Enter. That pressed Shut down on 2026-12-18.
- No dependency on WSearch or StartMenuExperienceHost. With the index off, file search walks the folders for up to 400 ms.
- Everything drawn is released 30 seconds after closing, and nothing is drawn while closed. Software rendering (WARP) keeps the GPU driver out of the process.
