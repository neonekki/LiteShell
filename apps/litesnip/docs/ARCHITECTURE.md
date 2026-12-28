# Architecture

LiteSnip is a hotkey owner and a capture process. Lited, the LiteShell supervisor, owns the hotkey and stays small. The process that holds screen frames exits after every capture, which returns all its memory to Windows.

```
Lited.exe      resident: hotkey, tray icon, commands, start with Windows, the other apps (lited/)
LiteSnip.exe   capture process: freeze, overlay, annotate, copy and save, then exit
%APPDATA%\LiteSnip\settings.ini   read by both; written by the user, the Hub, Toolkit and Lited (enabled only)
```

The root build stages both as `LiteShell.exe`, LiteSnip in its own folder.

## Code layout

```
src/common/   settings, paths, hotkey strings, log, protocol numbers, notifications. No windows.
src/core/     screen capture, crop, encoding, clipboard, files, the work after a capture. No UI.
src/tools/    annotation tools, canvas, text model, undo history, effects. No windows.
src/app/      LiteSnip.exe: startup order, overlay, bars, Save as
res/          manifests, version resource, settings.default.ini, icon
tests/        unit tests
```

| File | Role |
|---|---|
| `libs/litelib/ini.*` | INI document that edits the file text in place, so comments and unknown keys survive |
| `libs/litelib/appearance.h` | The only code that reads Windows' theme, accent, contrast and animation settings |
| `src/common/settings.*` | Typed settings, defaults, validation. The only place that knows key names |
| `src/common/hotkey_spec.*` | `"Win+Shift+S"` to modifiers and virtual key, and back |
| `src/common/paths.*` | Known folders, settings path, `%PICTURES%` expansion |
| `src/common/log.*` | Optional log file, opened per line |
| `src/common/notify.*` | Windows notifications. Lited can compile it too |
| `src/common/protocol.h` | Window class, message name, command numbers, status bits, error codes |
| `src/core/capture.*` | The grab on its own thread, monitor order, crop across monitors, the one-capture lock |
| `src/core/hdr.*` | DXGI duplication and the tone map for monitors that show HDR |
| `src/core/export.*` | WIC encoding (PNG, JPG, BMP), clipboard, file output that never leaves half a file |
| `src/core/finish.*` | Everything after "copy": clipboard, file, thumbnail, in the background |
| `src/core/filename.*` | `filename_pattern` tokens |
| `src/core/winlist.*` | Top-level window list for window mode |
| `src/tools/canvas.*` | Anti-aliased coverage drawing into 32-bit pixels |
| `src/tools/tool.h`, `shape.cpp` | `Shape` (one annotation as vectors) and the `ITool` interface |
| `src/tools/pen.cpp`, `rect.cpp`, `arrow.cpp`, `text.cpp`, `blur.cpp` | One file per tool |
| `src/tools/textedit.*` | The caret, the selection and the undo steps of a text being typed |
| `src/tools/registry.cpp` | The tool list in toolbar order; a new tool is one file plus one line here |
| `src/tools/doc.*` | The shapes in drawing order and the undo history |
| `src/tools/effect.*` | The mosaic and the blur, with a small cache |
| `src/tools/render.*` | Draws the shapes into the exported image |
| `src/app/main.cpp` | Startup order, what is copied and saved, messages to the user |
| `src/app/overlay.*` | One overlay window per monitor: input, selection, painting. `overlay.h` lists every key and mouse action |
| `src/app/toolbar.*`, `panel.*` | The bars and flyouts as lists of items, and what they are painted with |
| `src/app/access.*` | The bars for screen readers |
| `src/app/saveas.*` | The Windows file dialog |

`src/tools/` builds as its own library (`litesnip_tools`), so the unit tests use the same canvas, tools and history as LiteSnip.exe.

## Lited.exe

The files are in `lited/` at the root of the repo. `INTEGRATION.md` is its contract: commands, status bits, messages between the programs.

- One thread, blocked in `MsgWaitForMultipleObjectsEx`. No polling and no network. A second thread exists only while the keyboard hook does.
- C-style C++: no STL containers, no exceptions, no RTTI, static CRT, size-optimized. No Direct2D, DirectWrite, WIC or GDI+.
- The working set is trimmed after startup and after each tray menu use.
- Runs as the normal user. The manifest asks for `asInvoker`.
- The hidden window is a top-level window, because message-only windows miss the `TaskbarCreated` broadcast and `FindWindow` cannot see them.

### Load and apply

Runs at startup and on RELOAD.

1. If settings.ini is missing, create it from the `settings.default.ini` embedded in the exe.
2. Read and validate it. Invalid values fall back to defaults. Problems show one notification and set an error code.
3. Keep the `LiteShell` Run value while any app is on, remove it when none is.
4. Arm the hotkey if `enabled` is true, and start the waiting capture process.
5. Update the tray tooltip, and tell the Hub when the status changed.

### Hotkey

`lited/hotkey.*` takes the cheapest way that works:

1. `RegisterHotKey`. Works for every combination Windows does not own.
2. Win+Shift+S belongs to Explorer. While LiteStart has LiteHook.dll in there, the DLL hands the press to Lited.
3. Without that DLL, a `WH_KEYBOARD_LL` hook on a thread of its own, which only compares and posts.

2 and 3 need `takeover_windows_handler`. Before Win or Alt goes up after a swallowed combination, Lited injects VK 0xE8 (unassigned), tagged in `dwExtraInfo`, so Windows does not open Start or the menu bar. Explorer's `DisabledHotkeys` registry value is ignored on build 26300 (measured 2026-12-17). A normal-user hook does not see keys while an elevated window has the focus.

### Capture start

Task Manager shows a process that is a few hundred ms old outside the LiteShell group, and a capture freezes the screen in that moment. So one capture process always waits (`--standby <Lited pid>`), and the hotkey wakes it.

1. If the `Local\LiteSnipCapture` mutex exists, a capture is open: ignore the press.
2. Set the event `Local\LiteShell.CaptureGo.<Lited pid>`, which wakes one waiting process. With none waiting, start one with `--capture --t0 <QueryPerformanceCounter>`. Then call `AllowSetForegroundWindow` for it.
3. A second later, start the next waiting process.
4. Watch the process handle. An exit code of 0xC0000000 or more is a crash: error notification, error 9.

LiteSnip.exe takes the same mutex when it starts to capture and exits at once if it is held, which covers a race between two presses.

## LiteSnip.exe

Started by Lited, normally as the waiting process. One capture per process.

### Startup order

1. Resolve the paths, then wait for Lited's event.
2. Take the capture mutex; exit if another capture holds it.
3. Read settings.ini. Invalid values use defaults silently: Lited already reported them.
4. `CaptureStart` lists the monitors and starts the grab on a thread, the monitor under the cursor first.
5. Meanwhile build the window list (`EnumWindows`, z-order) and create the overlay's windows, cloaked.
6. Show the monitor under the cursor as soon as `CaptureWaitFirst` returns.
7. Show the other monitors when `CaptureOthers` is signaled. Only then take the foreground: a change of focus closes open menus and recolors title bars on monitors that are not grabbed yet.
8. Run the message loop until the user finishes.
9. Crop the selection out of the frames, draw the annotations into it, put it on the clipboard, close the overlay and release the mutex. The next capture may start.
10. The PNG, the file, state.ini, the sound and the notification follow. Then the process exits.

Monitors are ordered primary first, then left to right, then top to bottom. `{monitor}` and the Full screen list use this order.

### Capture

- GDI, `BitBlt` with `CAPTUREBLT` into one DIB section per monitor. With `include_cursor`, the pointer is drawn into its monitor's frame. Grabbing two 1080p monitors took 29 ms and 16.8 MB with GDI, against 178 ms and 73.5 MB with DXGI duplication.
- A monitor that shows HDR is grabbed through DXGI duplication in floating point instead, because GDI cuts its bright parts off. `HdrToSdr` maps it: normal windows keep their exact colors. Only when a real part of the picture is brighter than SDR white, as in a game or a film, is everything above three quarters of SDR white compressed to make room. When duplication fails, GDI does it. Direct3D loads only then.
- Windows that forbid being captured (`SetWindowDisplayAffinity`, protected video) are black. Windows does that, and there is no way around it.
- A monitor that cannot be grabbed gets no overlay window. When the one under the cursor cannot, the capture ends with a message.

### Overlay

Drawn on the CPU. Each frame stays as it was grabbed; a paint composes only what changed, in bands of 64 rows in one shared buffer: the frame dimmed, the selection undimmed, the annotations, the selection frame, the finished pictures of the bars. No second full-size bitmap exists.

Direct2D was tried first and dropped (PERF.md, Phase 2). Hardware render targets load the GPU driver: the overlay showed about 140 ms later and the process committed about 126,000 KB more. Software render targets committed about 110,000 KB more.

Colors, corners and motion come from `appearance.h` and the table in the suite's `docs/PLAN.md`.

### Window list

`EnumWindows` order is the z-order, so the first window containing the cursor is the one on top. Skipped: hidden and minimized windows, cloaked windows (other virtual desktops, suspended Store apps), click-through windows (`WS_EX_TRANSPARENT`, used by game and GPU overlays that would otherwise cover everything), layered windows at alpha 0, and the desktop (`Progman`, `WorkerW`). Rectangles are clipped to the desktop. A window covered by another shows what was on screen: the capture is the frozen screen, not the window's own content.

### Foreground

Windows lets a process take the foreground only in some cases. Lited's keyboard hook does not make Lited or LiteSnip.exe the last input receiver, so a plain `SetForegroundWindow` fails after the hotkey (21 of 21 runs). LiteSnip.exe then injects a zero-distance mouse move with `SendInput`, which makes it the last input receiver, and retries; that worked in 21 of 21 runs. Attaching to the foreground thread's input is the last fallback. Without the foreground the overlay still shows topmost, and a click on it gives it the keyboard.

### state.ini

`state.ini` next to settings.ini holds what LiteSnip remembers between captures: `[capture] last_mode`, `[annotation] custom_color`, `text_font`, `text_size`, `text_bold`, `text_italic`, `text_underline`, and `[saving] last_save_as_folder`. It is written only when one of them changed. The capture process never writes settings.ini; Lited writes only `[general] enabled` on ENABLE and DISABLE.

## Annotations

- A `Shape` stores the tool, color, width, font and points in virtual-screen pixels: the pen path, two corners, arrow tail and head, the text anchor and text.
- Shapes do not belong to the selection. They stay when the selection changes and are shown and exported clipped to it, so resizing the selection is the crop, and a crop that grows shows strokes that were drawn past the old edge.
- Widths and the font size are pixels at 100% scaling, multiplied by the scale of the monitor where the shape starts.
- `Doc` keeps the shapes and the history. Every change is an add, a delete, or a modify with copies of the shape before and after. A new change drops the redo entries. Selection resizes are not in the history.
- The same `ITool::Draw` code runs on screen and at export, so the file matches what was on screen. Export draws straight into the crop, 256 rows at a time, so its extra memory is a mask of that height.

### Drawing

`tools/canvas` is a small coverage rasterizer.

- A shape is first built as an 8-bit coverage mask, then blended once in its color. Where segments of one stroke overlap, the mask keeps the maximum, so a stroke has no darker joints.
- Coverage comes from the distance of each pixel center to the shape's edge. Axis-aligned rectangle strokes use exact pixel area.
- `CanvasInk` draws every mark on a soft shadow at 30%, so it can be read on any ground: a dark shadow under light colors, a light one under dark colors. `Bounds` includes it.
- The pen is a quadratic curve through the middle of every two points. A new point changes only the end of the stroke, which `PenTail` gives for the repaint, and nothing moves at the release.
- The arrow's shaft grows from a thin tail to its full width at a swept-back head. A short arrow is the same shape, only smaller.

### Text

- DirectWrite lays text out and makes the coverage of its letters, which then goes through the canvas like any other shape: grey smoothing, the same on every ground. Emoji keep their colors. `dwrite.dll` loads with the first text.
- Laid out texts are cached (8), so a caret that blinks costs no layout.
- Font names are GDI's, as Windows' font lists show them ("Segoe UI Semibold"). A font that is gone falls back to `[annotation] font`, then Segoe UI.
- `TextCaretRect`, `TextHit` and `TextStep` answer from the layout, so the caret is where the letters are, and never inside an emoji or between a letter and its accent. Letters that a font would join ("tti" in Calibri) stay apart, because the caret could not go between them.
- `TextEdit` is the editor without a window: caret, selection, insert, erase, word and line moves, up and down that remember their column, undo per word. The overlay turns keys, mouse and clipboard into its calls and updates the shape's bounds after a change.

### Hiding

The Hide tool (`blur_mode=mosaic`) is made so that what was under it cannot be found out from the picture:

- The area is cut into blocks of `blur_strength` + 4 pixels (at the monitor's scale), on a grid with a random shift.
- Each block gets the weighted median color of a neighborhood that reaches about as far as the area is high, rounded to 16 levels of brightness and 32 on each color axis. A median ignores thin strokes, so text leaves next to no trace in it.
- Each block's brightness then moves by a random amount of up to 20. The amounts come from SipHash with a key from Windows' cryptographic generator, made once per capture process. The same area gives the same mosaic in the overlay, in the file and in every copy of one capture, so nothing can be averaged there. Another capture has another key; averaging many of them gives back the median colors, not the text.
- It reads the screen with the annotations below it drawn in, so paint and text under a mosaic are hidden too. It reads only inside the selection, so overlay and export compute the same pixels.

`TestMosaicHides` renders digits, hides them and matches the result against all ten digits: no better than guessing. Two cases leave more, and a larger box avoids both: a tight box around bold digits that is also the whole selection, and digits as large as the box itself (400 px high). There the overall brightness still tells some digits apart.

`blur_mode=blur` is three box passes, for looks only: with some work it can be undone.

Results are cached (32), keyed by the area, the mode and a hash of everything below that shows through, so moving a shape under a mosaic recomputes it.

**No picture leaves without its hidden areas.** A shape that cannot be drawn, for want of memory or for any other reason, sets `Canvas::failed`. `RenderShapes` then fails, and nothing is copied or saved: the user gets a message instead.

## After the capture

| Action | Clipboard | File |
|---|---|---|
| Copy (button, Ctrl+C, double-click) | always | if `auto_save` is true or `on_confirm` has `save` |
| Save (button, Ctrl+S) | always | always, to `folder` |
| Save as (Ctrl+Shift+S) | once saved | the file chosen in the dialog; the format follows its extension (`.png`, `.jpg`, `.jpeg`, `.bmp`), else the chosen type. The dialog asks before overwriting |
| Cancel | no | no |

- The crop is copied out of the frames at native pixels. Areas no monitor covers are black.
- `FinishStart` puts the bitmap (`CF_DIBV5`) on the clipboard at once and only promises the PNG, because encoding is what takes long. A worker encodes, writes the file and makes the thumbnail. A program that asks for the PNG before it is ready waits for it. The clipboard keeps everything after the process exits.
- A clipboard that another program holds for half a second gets no picture. It is then saved to `folder` instead, and the message says so.
- Files are written under a temporary name and moved into place when complete, so a full disk leaves no half file and never harms an existing one. `folder` files never overwrite (SETTINGS.md, `filename_pattern`).
- Save as, and Copy with `close_after_copy=false`, run while the overlay is open.
- Before the overlay hides, the window that had the foreground gets it back. Otherwise Windows activates the next window, which can be the taskbar for a moment.
- `open_folder_after_save` opens Explorer with the file selected. `play_sound` plays the `SystemNotification` sound through winmm.dll, loaded only then.

### Notifications

`NotifyShow` shows a Windows notification through WinRT: a title, a line of text, a picture of the capture, and with a file the buttons "Open" and "Show in folder". The buttons open the file and the folder through their `file:` addresses, so no process has to wait for a click. A new notification replaces the last one.

- An unpackaged program needs a registered name: `HKCU\Software\Classes\AppUserModelId\LiteShell.Suite` gets `DisplayName` and `IconUri` (`LiteShell.png` in the install folder) with the first notification.
- The WinRT modules load only after the overlay closed: 16 ms and about 1.1 MB.
- When notifications are turned off, `NotifyShow` returns false. A success then stays silent, an error becomes a message box.
- The last notification can still be on the screen when the next capture starts, and is in the picture then.

### Messages the user sees

| Situation | Message |
|---|---|
| No monitor could be grabbed, or the overlay failed | "No screenshot": the screen could not be captured |
| Memory ran out for the crop, or a shape could not be drawn | "Screenshot not copied or saved", with the reason |
| Clipboard busy or refused, file saved | "Saved, but not copied", with the file |
| File not written | "Copied, but not saved", with the path and Windows' reason |
| Neither worked | "The screenshot is lost", with both reasons |
| Save as failed | A message box; the overlay stays open for another try |

While the overlay is open, errors are message boxes, because Windows holds notifications back behind a full-screen window.

## Settings file sharing

Several programs can touch settings.ini: a text editor, the Hub, Toolkit, and Lited (only `[general] enabled`). All writers follow the same rules: change only the affected lines, keep everything else, replace the file in one step. Readers never see a half-written file. Two writers at the same moment can still lose one change; the window is milliseconds and every writer acts only on a user click.
