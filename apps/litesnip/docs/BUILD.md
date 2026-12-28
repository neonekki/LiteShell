# Building LiteSnip

The root `build.cmd` builds and tests the whole suite and is the normal way. This page is for LiteSnip and Lited alone.

```powershell
apps\litesnip\build.cmd C:\b\litesnip
```

The script finds Visual Studio 2022 with `vswhere`, configures with CMake and Ninja, builds Release and runs the unit tests. Arguments: build folder (default `out\` in this folder) and configuration (`Release` or `Debug`). Use a short build folder when the repo path is long, because MSVC fails on object paths over 250 characters.

| Output | What |
|---|---|
| `Lited.exe` | The supervisor, staged as `out\LiteShell\LiteShell.exe` by the root build |
| `LiteSnip.exe` | The capture process, staged as `LiteSnip\LiteShell.exe` |
| `litesnip_tests.exe` | Unit tests, also run by `ctest --test-dir <build folder>` |

Run the suite from `out\LiteShell`: Lited starts `LiteSnip\LiteShell.exe` beside itself, so a bare build folder cannot capture. `LiteShell.exe --settings <file>` uses another LiteSnip settings file.

## Compiler and linker flags

| Flag | Why |
|---|---|
| `/MT` (static CRT) | No VC++ redistributable needed, one less DLL to load |
| `/O1 /Os /Gy` | Smallest code |
| `/GL` and `/LTCG` | Whole-program optimization across the libraries and the exes |
| `/OPT:REF /OPT:ICF` | Drop unused and fold identical functions |
| `/GR-`, `/EHs-c-`, `_HAS_EXCEPTIONS=0` | No RTTI, no exceptions |
| `/W4 /permissive- /utf-8` | Warnings, standard conformance, UTF-8 sources |
| `/GS` (default, kept) | Stack buffer checks, a few bytes per function |

The manifests set per-monitor DPI awareness v2 and `asInvoker`. The version is the suite's, from `installer/version.h`.

WIC, Direct3D, DXGI and DirectWrite are delay-loaded into `LiteSnip.exe`: each costs time and memory that most of a capture does not need.
