# LiteBar

LiteShell's taskbar app. It restyles Windows 11's own taskbar: material (acrylic, clear, tinted, solid), a floating bar or
split islands, the app indicators, the clock and the hover previews. Every setting starts at Windows' own look, and then
LiteBar loads nothing into Explorer. It is under LiteShell's license, PolyForm Noncommercial 1.0.0.

The settings are in `%APPDATA%\LiteBar\settings.ini`. The LiteShell Hub writes them; `settings.schema.json` lists every key.
Colors, light or dark mode and OLED black come from `libs/litelib/appearance.h`, like in the rest of the suite.

## The program

`TaskbarLite.exe`, installed as `LiteBar\LiteShell.exe`, does its work and exits:

| Switch | What it does |
| --- | --- |
| `--apply` | makes the taskbar look like the settings say. Lited runs it at sign-in, after Explorer restarts and after a change |
| `--off` | puts Windows' look back at once and takes the DLL out of Explorer |
| `--probe` | writes what the DLL sees to `%TEMP%\LiteBar.probe.log` and leaves again. Changes nothing, takes about 12 seconds |

Exit codes: 0 done, 2 an older DLL is in Explorer until it restarts, 3 failed, 4 Explorer crashed. `%TEMP%\LiteBar.log` has
the last run.

## How it works

The taskbar is XAML inside `explorer.exe`. `TaskbarLite.exe` loads `TaskbarLiteTap.dll` there with a message hook, and the DLL
attaches to XAML diagnostics, the interface behind Visual Studio's live visual tree. From then on Windows tells it when a
taskbar, a button or a preview appears. A changed setting is one posted message and shows in a few milliseconds. No timer
runs and nothing polls while the taskbar rests.

**It undoes itself.** Every write to an element of Windows goes through one function that keeps the value from before. `--off`
puts all of them back, removes LiteBar's own plates and unloads the DLL, so an update needs no Explorer restart. When Windows
holds the DLL, the look still goes and the DLL sleeps until Explorer restarts. Two builds are never loaded at once.

**It guards Explorer.** After an apply, `TaskbarLite.exe` watches Explorer for 15 seconds. When Explorer crashes in that time,
LiteBar turns itself off in the settings and says so. A normal restart does not count.

## Files

| File | What it is |
| --- | --- |
| `TaskbarLite.cpp` | the program: loads and unloads the DLL, guards Explorer |
| `TaskbarLiteTap.cpp` | the DLL: finds the elements, styles them, puts them back |
| `look.h` | the rules for materials and islands, without XAML |
| `settings_ini.h`, `tap.h` | the settings, and what the program and the DLL agree on |
| `tests/settings_test.cpp` | checks the settings and `look.h`; the root build runs it |
| `tests/bar_host.cpp` | three imitation taskbars in a process of their own, for everything else |
| `build.bat`, `tests/test.cmd` | the build, and all tests |

`tests\out\bar_host.exe --show` shows the imitation taskbars on the screen.

## Limits

- Windows 11 x64, 22H2 or newer. The element names are Windows' own and can change with any update. What LiteBar does not
  find stays as Windows made it.
- Only one tool at a time can attach to Explorer's XAML. Windhawk's taskbar mods and TranslucentTB get in the way.
- A taskbar at the side of the screen gets a material but no floating shape. A contrast theme keeps Windows' colors.
