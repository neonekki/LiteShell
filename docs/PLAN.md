# LiteShell design and decisions

One suite of three apps (LiteStart, LiteSnip, LiteBar), run by Lited and managed from the LiteShell Hub. It was called NeonTools until 0.11.1, and Pico until 0.4.1. 1.0.0-beta.1 is the first LiteShell release and the first beta.

The goal of the beta: every surface passes as Microsoft's own, nothing runs while idle that does not have to, and it looks nothing like the alpha.

## Decisions

| Topic | Decision |
|---|---|
| Names | Suite LiteShell; LiteStart, LiteSnip, LiteBar, LiteShell Hub; supervisor Lited. The Hub calls its pages by what they control: Start, Taskbar, Screenshots |
| Processes | Lited is the resident supervisor. LiteStart is its child when enabled, and LiteSnip spawns on demand per capture (no idle standby process). Task Manager shows one "LiteShell (n)" group |
| Tray | One icon, owned by Lited. Left click opens the Hub. Right click: Hub, Take screenshot, Restart, Exit. Exit leaves Windows' own Start blocked |
| Autostart | One Run value `LiteShell`: under HKLM from setup's task, else under HKCU while an app is on |
| Hub | WinUI 3, self-contained, runs as the normal user, exits fully when closed. It holds every setting of the suite |
| Admin | One UAC prompt for install and update. LiteStart may ask when a user turns it on or off, to block or restore Windows' own Start host |
| Install location | `C:\Program Files\LiteShell\` for all users. Settings per user under `%APPDATA%\<App>\` |
| Installers | One suite installer; each app is a component. No standalone installers or daemons |
| Explorer DLLs | Two: `LiteHook.dll` (Start, loaded by LiteStart) and `TaskbarLiteTap.dll` (taskbar, loaded by LiteBar), each on its own |
| Versions | One version for the whole suite, in `installer/version.h`. `LiteHook.dll` has its own number |
| Repo | One public monorepo, `neonekki/LiteShell`, with the history of the three former repos |
| License | PolyForm Noncommercial 1.0.0 (decided 2026-12-21; earlier versions were MIT with a credit line) |
| Windows | Windows 11 22H2 (build 22621) or later, x64. Windows 10 was dropped with the beta |
| Coming from NeonTools | Setup removes NeonTools and keeps the pins. Settings start clean |
| Updates | Checked only while the Hub is open. Nothing checks in the background |

### Look

| Topic | Decision |
|---|---|
| Theme | Windows' light or dark mode, or one OLED black option. Shared by the suite |
| Material | Acrylic, Mica, Mica Alt or solid, each app its own choice, in every theme. OLED black keeps them too; with solid it is true #000000 |
| Accent | Windows' accent, or one custom color for the whole suite |
| Motion | One Fluent style. Off when Windows' animation effects are off, or by one switch for the suite. No styles, no speed |
| System or app mode | Start, the tray menu and the taskbar follow Windows' system mode; the Hub and LiteSnip follow the app mode |

### Apps

| Topic | Decision |
|---|---|
| Start layouts | Bar (the default) and Classic. Modern is gone |
| Bar | Opens small: the search box and one row of pinned and recent apps. Grows when typing, results left and details right |
| Classic | Pins are a list, like Windows 7, with one scrolling list of every program below |
| Pins | One list for both layouts; the old favorites joined it |
| Start options | Compact view stays. Menu size, row count, separate power buttons, the search bar line and Less padding are gone |
| Start commands | End process stays. Quicklinks, scripts and aliases are gone. New: switch to an open window by typing its name |
| Confirmations | Empty Recycle Bin and End process ask first |
| Start memory | Graphics memory is released 15 s after the menu closes; idle Start runs in EcoQoS with DWM visual root detached |
| Taskbar | Clean materials, floating bar, split islands, app indicators, clock and tray options (time only, semibold). New users get Windows' own look until they choose |
| Floating taskbar | Always floats, also under a maximized window |
| Taskbar menus | LiteBar no longer colors the right-click menus of taskbar apps |
| Screenshots | No new tools. Hiding part of a picture uses a mosaic that cannot be undone. A finished selection can move and placed text can be edited |
| Screenshot message | A real Windows notification |
| Screenshot drawing | Stays on the CPU: GPU drawing cost about 100 MB while open |

## Architecture

```
LiteShell.exe (Lited)  resident, unelevated, one hidden top-level window
  |- tray icon, Run value, LiteSnip capture hotkey, commands from the Hub
  |- waits on LiteStart's process handle; restarts it after a crash, at most 3 times in half an hour
  |- TaskbarCreated -> runs LiteBar again
  `- children
       LiteStart\LiteShell.exe   resident when enabled; hooks explorer with LiteHook.dll, again after TaskbarCreated
       LiteSnip\LiteShell.exe    spawned on demand per capture (zero idle process)
       LiteBar\LiteShell.exe     loads TaskbarLiteTap.dll into explorer, applies the look, exits
       Hub\LiteShell.exe         when opened
```

Everything waits on events. Nothing polls while idle.

- The Hub is unelevated. Only the installer needs admin, so the Hub needs no UIPI workarounds.
- Nothing in explorer watches Lited, so Lited lives in top-level `lited/` and stays small and stable.
- The Hub finds apps in its own install folder, hides uninstalled apps, and needs no detection key.
- Programs talk with window messages: `libs/litelib/protocol.h`, documented in LiteSnip's `docs/INTEGRATION.md`. They cost nothing while idle.

## The shared look

`libs/litelib/appearance.h` is the only code that reads Windows' mode, accent, transparency, contrast and animation settings. `LiteLookLoad()` returns the colors every program paints with. Never read those settings anywhere else, and never write a color into an app when the table has one.

The suite's file is `%APPDATA%\LiteShell\settings.ini`. Only the Hub writes it, then sends `LITED_CMD_APPEARANCE`.

| Key | Values | Default |
|---|---|---|
| `[appearance] theme` | `windows`, `oled` | `windows` |
| `[appearance] accent` | `windows`, `#RRGGBB` | `windows` |
| `[appearance] animations` | `true`, `false` | `true` |
| `[appearance] blur_strength` | `0` to `100` | `62` |
| `[hub] material` | `mica`, `mica_alt`, `acrylic`, `solid` | `mica` |

The other numbers, for every surface:

| Group | Values |
|---|---|
| Type (Segoe UI Variable) | Caption 12/16, body 14/20, body strong 14/20 semibold, subtitle 20/28 semibold, title 28/36 semibold |
| Corners | 4 for rows and controls, 8 for panels, menus and windows |
| Spacing | 4, 8, 12, 16, 24, 32 |
| Rows | 40, or 32 in compact view |
| Motion | Fade 83 ms linear. Enter 167 or 250 ms with (0,0,0,1). Move 167 ms with (.55,.55,0,1). Leave 83 to 167 ms with (1,0,1,1) |

## Settings schema

The Hub builds each app's page from `apps/<app>/settings.schema.json`. A setting without a line there does not show. The app owns the file; the Hub owns how each type looks.

```json
{ "id": "litebar", "name": "Taskbar", "description": "...", "file": "%APPDATA%\\LiteBar\\settings.ini",
  "groups": [
    { "title": "Shape", "items": [ ... ] },
    { "title": "Clock and tray", "glyph": "E823", "collapsed": true, "items": [ ... ] }
  ] }
```

A group is a titled list of cards; with `"collapsed": true` it is one expander that starts closed. Items:

| `type` | Shows as | Extra keys |
|---|---|---|
| `bool` | Switch | |
| `choice` | Drop-down list | `choices`: `[["value", "Label"], ...]` |
| `tiles` | Picture tiles, for a page's main choice | `choices`, as above. The Hub draws the pictures |
| `int` | Slider with the number | `min`, `max`, `unit` |
| `color` | Color button with a picker | `auto`: `["accent", "Windows accent"]`, a value that is not a color |
| `text` | Text box | |
| `folder`, `folders` | Folder picker; `folders` keeps several with `;` between them | |
| `hotkey` | Shortcut picker | |

Every item has `section`, `key`, `type`, `label` and `default`, and may have `description`, `glyph` (Segoe Fluent Icons, hex) and `when`: `{ "section": "bar", "key": "material", "is": ["tinted"] }`, which disables the item while the other setting has another value.

Labels are sentence case, short, and say what the setting does. A description is there only when it adds something.

## Still open

- No code signing: SmartScreen warns on install.
