# LiteSnip

The screenshot tool of [LiteShell](../../README.md), for Windows 11 (Windows 10 22H2 is experimental). It replaces Win+Shift+S. Press the hotkey, pick a region, window or screen, mark it up, and copy or save.

- Lited owns the hotkey and the tray icon. It keeps one `LiteSnip\LiteShell.exe` waiting (well under 1 MB), which takes the next capture and then exits.
- Settings are on the Hub's LiteSnip page or in `%APPDATA%\LiteSnip\settings.ini`.
- No network access and no telemetry.

| Doc | What |
|---|---|
| [ARCHITECTURE](docs/ARCHITECTURE.md) | How Lited and the capture process work, and why |
| [BUILD](docs/BUILD.md) | Building this app alone, compiler flags |
| [SETTINGS](docs/SETTINGS.md) | Every key in `settings.ini` |
| [INTEGRATION](docs/INTEGRATION.md) | Commands, status bits and error codes for other programs (a public contract) |
| [TESTING](docs/TESTING.md) | Manual test checklist |
| [PERF](docs/PERF.md) | Measurements |
