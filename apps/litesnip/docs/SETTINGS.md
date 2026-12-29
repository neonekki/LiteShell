# settings.ini reference

LiteSnip keeps all settings in one plain text file per Windows user:

```
%APPDATA%\LiteSnip\settings.ini
```

`%APPDATA%` is the Roaming AppData known folder (`FOLDERID_RoamingAppData`), usually `C:\Users\<name>\AppData\Roaming`. The file never lives in Program Files, because a normal user cannot write there.

The source of truth for keys and defaults is `src/common/settings.cpp`. The shipped template is `res/settings.default.ini`. The Hub builds its Screenshots page from `settings.schema.json`. A unit test fails when the four disagree about a key or a default.

Other files in the same folder, not settings: `state.ini` (what LiteSnip remembers between captures: the last mode, the custom color, the last Save As folder) and `litesnip.log`. Toolkit leaves both alone.

## File rules

| Rule | Detail |
|---|---|
| Encoding | UTF-8. A BOM is accepted and kept on write. Other encodings make the file unreadable: LiteSnip then uses all defaults and reports error 3 |
| Size | Up to 1 MB |
| Sections | `[name]`, case-insensitive |
| Keys | `key=value`, case-insensitive. Spaces around `=` are ignored |
| Comments | A line starting with `;` or `#`. An inline comment starts at a `;` that follows a space or tab: `dim_opacity=0.5 ; half` |
| Values | Trimmed. A `;` with no space before it is part of the value: `a;b` |
| Duplicates | The first occurrence of a key in a section wins |
| Missing key | Uses the default, silently |
| Invalid value | Uses the default. Lited shows a notification naming the first invalid key, and GET_STATUS reports error 4 |
| Unknown keys and sections | Ignored on read, kept on write |
| First run | If the file is missing, Lited creates it from the embedded `settings.default.ini` |

Booleans accept `true`, `false`, `1`, `0`, `yes`, `no`, `on` and `off`. Names in lists and choices are case-insensitive.

## When changes apply

| Keys | Applies |
|---|---|
| `[general] enabled`, `log_level`, all of `[hotkey]` | After Lited reloads: Toolkit sends RELOAD, the Hub saves a change, or the user picks Restart in the tray menu |
| Everything else | At the next capture. LiteSnip.exe reads the file every time it starts |

## [meta]

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `schema_version` | integer | `1` | 1 or more | Bumped only on a breaking change. A value above what the build knows shows a warning (error 5); known keys still load |

## [general]

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `enabled` | bool | `true` | | `false` disarms the hotkey. The Hub, ENABLE and DISABLE write this key |
| `log_level` | choice | `off` | `off`, `error`, `debug` | Log file: `litesnip.log` next to settings.ini, rotated to `litesnip.log.old` at 1 MB |

## [hotkey]

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `capture` | hotkey | `Win+Shift+S` | Modifiers `Win`, `Ctrl`, `Alt`, `Shift` plus one key: `A`-`Z`, `0`-`9`, `F1`-`F24`, `PrintScreen` (`PrtSc`), `Pause`, `Insert`, `Delete`, `Home`, `End`, `PageUp`, `PageDown`, `Space` | A letter, digit or Space needs `Win`, `Ctrl` or `Alt`, so typing keeps working. `PrintScreen` alone is allowed |
| `takeover_windows_handler` | bool | `true` | | `true`: Lited overrides Windows (`Win+Shift+S`) or another app if the shortcut is already taken (ARCHITECTURE.md, Hotkey). `false`: only uses `RegisterHotKey` (zero hooks; fails with error 1 if taken) |

## [capture]

Read by LiteSnip.exe at every capture.

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `default_mode` | choice | `region` | `region`, `window`, `fullscreen` | Mode selected when the overlay opens |
| `remember_last_mode` | bool | `true` | | Start in the mode the last capture ended in, instead of `default_mode`. LiteSnip keeps it in `state.ini` next to settings.ini |
| `fullscreen_default_target` | choice | `current_monitor` | `current_monitor`, `all` | What the Full screen button (and a click in Full screen mode) captures without its menu. `current_monitor` is the monitor under the cursor |
| `dim_opacity` | number | `0.45` | 0.0 to 0.9 | Darkness of the frozen screen outside the selection |
| `show_dimensions` | bool | `true` | | The width and height of the selection beside it |
| `include_cursor` | bool | `false` | | Draw the mouse cursor into the screenshot |

## [annotation]

Read by LiteSnip.exe at every capture.

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `default_tool` | choice | `pen` | `pen`, `rectangle`, `arrow`, `text`, `blur`, `select` | Tool selected when the edit bar appears |
| `palette` | color list | `#FF3B30,#34C759,#FFFFFF` (red, green, white) | 1 to 6 colors, each `#RRGGBB` | The colors to pick from. A custom color follows them; it comes from a picker and is kept in `state.ini` |
| `default_color_index` | integer | `0` | 0 to palette size minus 1 | |
| `widths` | integer list | `2,4,8` | Exactly 3 values, each 1 to 64 (pixels) | Pixels at 100% scaling; on a 125% monitor a 4 becomes 5. `widths[default_width_index]` is the starting thickness. The thickness slider and the mouse wheel then set any value from 1 to 64 |
| `default_width_index` | integer | `1` | 0, 1, 2 | |
| `rectangle_filled` | bool | `false` | | Filled rectangles instead of outlines |
| `font` | text | `Segoe UI` | Font family name, up to 63 characters | Text tool, until a font is picked in the edit bar (remembered in `state.ini`) |
| `font_size` | integer | `24` | 6 to 200 | Text tool, in pixels at 100% scaling, like `widths`, until a size is picked in the edit bar |
| `blur_mode` | choice | `mosaic` | `mosaic`, `blur` | The Hide tool. `mosaic` cannot be undone (ARCHITECTURE.md, Hiding). `blur` can: use it for looks only. `pixelate`, the alpha's name, means `mosaic` |
| `blur_strength` | integer | `12` | 4 to 48 | In pixels at 100% scaling: the mosaic's blocks are 4 larger than this, the blur reaches about 1.5 times as far. Both read only the captured screen inside the selection |

## [after_capture]

Read by LiteSnip.exe at every capture.

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `on_confirm` | action list | `copy` | `copy`, or `copy,save` | Finishing (Copy, Ctrl+C, a double-click) always copies. With `save` it also saves to `folder`, like `auto_save=true` |
| `close_after_copy` | bool | `true` | | With `false` a copy leaves the capture open |
| `close_after_save` | bool | `true` | | Save as (Ctrl+Shift+S) closes the capture after a successful save. With `false` the overlay stays for more edits. The Save button always closes |
| `show_toast` | bool | `true` | | A Windows notification with a small picture, and with buttons to open the file or its folder when there is one. Each capture replaces the last one's. Errors show as notifications either way |
| `play_sound` | bool | `false` | | The Windows "Notification" sound (`SystemNotification`) on copy or save |
| `open_folder_after_save` | bool | `false` | | Open Explorer with the saved file selected, after an automatic save or Save as |

## [saving]

Read by LiteSnip.exe at every capture.

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `auto_save` | bool | `false` | | `true` saves every finished screenshot to `folder` too. The Save button saves either way. |
| `folder` | path | `%PICTURES%\LiteSnip` | Up to 259 characters | `%PICTURES%` at the start is the Pictures known folder (follows OneDrive). Other `%VAR%` environment variables expand. Created if missing |
| `subfolder_by_date` | bool | `false` | | Save into a `yyyy-MM` subfolder, created when missing |
| `format` | choice | `png` | `png`, `jpg`, `bmp` | Encoded with WIC |
| `jpeg_quality` | integer | `92` | 1 to 100 | Only for `jpg` |
| `filename_prefix` | bool | `true` | | `false` removes a leading `LiteSnip` and the `_`, `-`, space or `.` after it from `filename_pattern`, so `LiteSnip_2026-12-18_14-03-22.png` becomes `2026-12-18_14-03-22.png`. Also applies to the name Save as proposes |
| `filename_pattern` | text | `LiteSnip_{yyyy}-{MM}-{dd}_{HH}-{mm}-{ss}` | Up to 127 characters, none of `\ / : * ? " < > \|` | Tokens below. The extension comes from `format` |
| `on_conflict` | choice | `append_number` | `append_number` | An existing file is never overwritten. A pattern without `{n}` gets `_2`, `_3` and so on |
| `save_as_remember_last_folder` | bool | `true` | | Save as opens in the folder used last time (`state.ini` `[saving] last_save_as_folder`); otherwise, and the first time, in `folder` |

`filename_pattern` tokens are case-sensitive:

| Token | Value |
|---|---|
| `{yyyy}` `{MM}` `{dd}` | Year, month, day of the capture, local time |
| `{HH}` `{mm}` `{ss}` `{ms}` | Hour (24 h), minute, second, millisecond (3 digits) |
| `{n}` | A number from 1 that gives a file name not taken yet in the folder: the next one, or one of a deleted file |
| `{mode}` | `region`, `window` or `fullscreen` |
| `{monitor}` | Number of the monitor holding most of the capture: the primary monitor is 1, the others follow left to right, then top to bottom |

Any other `{word}` stays in the name as typed.

## [clipboard]

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `formats` | format list | `png,dib` | Any of `png`, `dib`, at least one | `png` is the registered "PNG" format (browsers, Discord). `dib` is `CF_DIBV5` (Paint, Office) |

## [ui]

| Key | Type | Default | Valid values | Notes |
|---|---|---|---|---|
| `style` | choice | `lite` | `lite`, `win11` | Look of the bars and selection. `lite`: smoked glass, pill corners and accent dot. `win11`: Windows 11 Fluent look |
| `bar_style` | choice | `blur` | `blur`, `solid` | Background of the bars and menus. `blur`: acrylic, made from the frozen screen under them. `solid`: a plain color. High contrast and Windows' own transparency switch turn acrylic off |
| `toolbar_position` | choice | `auto` | `auto`, `below`, `above` | `auto`: below the selection, above if there is no room, inside for a full-screen selection. `below` and `above` go inside when their side has no room |
