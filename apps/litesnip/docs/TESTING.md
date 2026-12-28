# Test checklist

The build runs `litesnip_tests.exe`: settings against the shipped file, SETTINGS.md and the schema, hotkey strings, file names, crop, encoding, files on a full disk and in a read-only folder, a busy clipboard, the canvas, every mark drawn whole and in parts, the text model, undo history, and that a mosaic hides digits. The tests run in a window station of their own, so the clipboard of the person who builds stays as it is. `litesnip_tests.exe` prints "lock not tested" when a capture is open meanwhile.

The rest is manual.

## Lited

- Win+Shift+S starts a capture, and the Start menu stays closed. A second press during a capture does nothing.
- Another hotkey works. A hotkey in use elsewhere shows a warning and the tray tooltip says "not available".
- A missing `settings.ini` is created again. An invalid value shows a notification that names the key.
- The tray icon and the hotkey work after Explorer restarts, and LiteBar's look returns.
- A second start exits and shows "already running". `--quit` leaves nothing running.
- After Lited quits, Windows' own Win+Shift+S works again.
- Task Manager shows every process under one "LiteShell (n)" group, also during a capture.

## Capture and overlay

- Region, Window and Full screen give the exact pixels, across monitors and at 100%, 125%, 150% and 200%.
- The monitor under the cursor freezes first, the others right after it. A menu that was open is in the picture on every monitor.
- The bars never appear in the image.
- On a monitor that shows HDR: normal windows keep their colors, and a film or a game is neither washed out nor cut off.
- Untested: real HDR content, an elevated window in front, exclusive fullscreen games, an auto-hidden taskbar.

## Annotation

- Pen, rectangle, arrow, text and Hide draw on screen as in the saved file. Undo and redo work.
- Marks can be read on white, black and a photo, in light and dark colors.
- Text: click into it, select with the mouse and with Shift, move by words and lines, type an emoji, use an input method, paste several lines.
- Resizing the selection crops, and strokes past the old edge come back.
- The custom color, the thickness and the text style keep their values for the next capture.

## Finish and save

- Copy, then paste at once in Discord, a browser, Paint and Word. Paste again after a few seconds.
- Press the hotkey right after Copy: the next capture opens.
- Save writes to the folder and copies. Ctrl+Shift+S opens Save as.
- An existing file is never overwritten. A folder that cannot be written shows a message, and the image is still copied.
- The notification shows the picture; "Open" and "Show in folder" work after LiteSnip is gone. With notifications turned off in Windows, a success stays silent and an error is a message box.
- The sound and "open folder" work when turned on.
