// The LiteShell control contract. apps/litesnip/docs/INTEGRATION.md documents every public value here.
// Numbers are part of the public contract: never renumber, only add.
#pragma once

// The daemon's hidden top-level window. Find it with FindWindowW(LITESNIP_DAEMON_WINDOW_CLASS, nullptr).
#define LITESNIP_DAEMON_WINDOW_CLASS L"LiteShell.Lited"   // Lited.exe hosts the LiteShell supervisor

// RegisterWindowMessageW(LITESNIP_COMMAND_MESSAGE) gives the message id.
// Send it with wParam = command, lParam = 0 (or arg for OPEN_HUB/WATCH). The return value is the result.
// WM_COPYDATA with dwData = command does the same (lpData is ignored in v1).
#define LITESNIP_COMMAND_MESSAGE L"LiteSnip.Command"

// Named mutexes.
#define LITESNIP_DAEMON_MUTEX L"Local\\LiteShellSupervisor"
#define LITESNIP_CAPTURE_MUTEX L"Local\\LiteSnipCapture"

enum LiteSnipCommand {
    LITESNIP_CMD_RELOAD = 1,       // re-read settings.ini, re-arm hotkey, re-apply startup. Returns 1
    LITESNIP_CMD_ENABLE = 2,       // set [general] enabled=true in settings.ini and arm the hotkey. Returns 1
    LITESNIP_CMD_DISABLE = 3,      // set [general] enabled=false and disarm the hotkey. Returns 1
    LITESNIP_CMD_GET_STATUS = 4,   // returns the status value below
    LITESNIP_CMD_QUIT = 5,         // clean exit, returns 1 before the window closes
    LITESNIP_CMD_CAPTURE = 6,      // starts a capture. Returns 1, or 0 when LiteSnip is off or not installed
    LITESNIP_CMD_GET_VERSION = 7,  // returns (major << 16) | (minor << 8) | patch
    // LiteShell: the other apps Lited runs. The Hub sends these. Each returns 1.
    LITED_CMD_START_ON = 8,        // LiteStart -enable (it asks for admin), then it runs as Lited's child
    LITED_CMD_START_OFF = 9,       // LiteStart turns itself off and exits
    LITED_CMD_START_SETTINGS = 10, // LiteStart's settings: the same as LITED_CMD_OPEN_HUB with LITE_PAGE_START
    LITED_CMD_TASKBAR_ON = 11,     // [general] enabled=true in LiteBar's settings.ini, then apply
    LITED_CMD_TASKBAR_OFF = 12,    // [general] enabled=false, then restore Windows' look
    LITED_CMD_TASKBAR_APPLY = 13,  // TaskbarLite.exe --apply (or direct TAP_APPLY), when LiteBar is on
    LITED_CMD_OPEN_HUB = 14,       // lParam = LiteHubPage. Opens the Hub there, or moves an open Hub to it. Returns 1
    LITED_CMD_APPEARANCE = 15,     // the suite's settings.ini (libs/litelib/appearance.h) changed: Lited, LiteStart and
                                   // LiteBar read it again. LiteSnip reads it at each capture. Returns 1
    LITED_CMD_START_RELOAD = 16,   // LiteStart reads its settings.ini again. Returns 0 when it is not running
    LITED_CMD_START_RESET_USED = 17, // LiteStart forgets its most used list. Returns 0 when it is not running
    LITED_CMD_WATCH = 18,          // lParam = a window (0 to stop): Lited posts it LITED_CHANGED_MESSAGE, wParam = the
                                   // status value, when that value changes. One window at a time. Returns 1
    LITESNIP_CMD_INTERNAL_ALREADY_RUNNING = 100,   // sent by a second Lited.exe; not for Toolkit
    LITESNIP_CMD_INTERNAL_NOTIFY = 101,  // WM_COPYDATA only: lpData is a LiteSnipNotify. Shows a tray notification. Returns 1
};

// Payload of LITESNIP_CMD_INTERNAL_NOTIFY. Bits 0..7 of level are LITESNIP_NOTIFY_*; bits 8..15 optionally hold
// (LiteHubPage + 1), with 0 defaulting to LITE_PAGE_SCREENSHOTS so existing callers stay binary-compatible.
#define LITESNIP_NOTIFY_INFO 0
#define LITESNIP_NOTIFY_WARNING 1
#define LITESNIP_NOTIFY_ERROR 2
#define LITESNIP_NOTIFY_LEVEL(v) ((v) & 0xFFu)
#define LITESNIP_NOTIFY_WITH_PAGE(lvl, page) ((unsigned)(lvl) | ((unsigned)((page) + 1) << 8))
#define LITESNIP_NOTIFY_PAGE(v) (((v) >> 8) ? (int)(((v) >> 8) - 1) : LITE_PAGE_SCREENSHOTS)
struct LiteSnipNotify {
    unsigned level;          // LITESNIP_NOTIFY_* (or LITESNIP_NOTIFY_WITH_PAGE)
    wchar_t text[256];       // zero-terminated
};

// GET_STATUS result: flags in bits 0-15, last error code (LiteSnipError) in bits 16-31.
enum LiteSnipStatusFlags {
    LITESNIP_STATUS_RUNNING = 0x0001,           // always set when the daemon answers
    LITESNIP_STATUS_ENABLED = 0x0002,           // [general] enabled is true
    LITESNIP_STATUS_HOTKEY_ACTIVE = 0x0004,     // a hotkey press will start a capture
    LITESNIP_STATUS_TAKEOVER_ACTIVE = 0x0008,   // shortcut overridden via LiteHook.dll or fast-path keyboard hook
    LITESNIP_STATUS_SETTINGS_WARNING = 0x0010,  // settings.ini had unreadable or invalid values
    LITESNIP_STATUS_STARTUP_REGISTERED = 0x0020,// the Run entry exists
    LITED_STATUS_START_ENABLED = 0x0040,        // LiteStart's [general] enabled is true
    LITED_STATUS_START_RUNNING = 0x0080,        // Lited's LiteStart child is running
    LITED_STATUS_TASKBAR_ENABLED = 0x0100,      // LiteBar's [general] enabled is true
};

enum LiteSnipError {
    LITESNIP_ERR_NONE = 0,
    LITESNIP_ERR_HOTKEY_TAKEN = 1,        // RegisterHotKey failed: another program owns the combo
    LITESNIP_ERR_HOOK_FAILED = 2,         // SetWindowsHookExW failed
    LITESNIP_ERR_SETTINGS_UNREADABLE = 3, // settings.ini exists but could not be read or is not UTF-8
    LITESNIP_ERR_SETTINGS_INVALID = 4,    // some values were invalid and fell back to defaults
    LITESNIP_ERR_SETTINGS_NEWER = 5,      // schema_version is newer than this build understands
    LITESNIP_ERR_SETTINGS_WRITE = 6,      // settings.ini or its folder could not be written
    LITESNIP_ERR_STARTUP_KEY = 7,         // the Run entry could not be written or removed
    LITESNIP_ERR_SPAWN_FAILED = 8,        // LiteSnip.exe could not be started
    LITESNIP_ERR_CAPTURE_CRASHED = 9,     // LiteSnip.exe ended with a crash code; that screenshot is lost
};

#define LITESNIP_STATUS_ERROR(status) ((unsigned)(((status) >> 16) & 0xFFFF))

// ---- between LiteShell's own programs

// The Hub's pages, for LITED_CMD_OPEN_HUB. The Hub's command line takes the number too: --page 2.
enum LiteHubPage {
    LITE_PAGE_HOME = 0,
    LITE_PAGE_APPEARANCE = 1,
    LITE_PAGE_START = 2,
    LITE_PAGE_TASKBAR = 3,
    LITE_PAGE_SCREENSHOTS = 4,
    LITE_PAGE_SYSTEM = 5,
};
#define LITE_HUB_PAGE_MESSAGE L"LiteShell.Hub.Page"   // registered; Lited posts it to an open Hub, wParam = LiteHubPage
#define LITED_CHANGED_MESSAGE L"LiteShell.Changed"    // registered; see LITED_CMD_WATCH

// LiteStart & LiteHook IPC names shared between LiteStart, LiteHook.dll, and Lited.
#define LITESTART_MENU_CLASS L"LiteStart.Menu"
#define LITESTART_HOOK_WINDOW_CLASS L"LiteStart.HookWindow"
#define LITESTART_OPEN_PROPERTY L"LiteStart.Open"
#define LITESTART_HOOKED_PROPERTY L"LiteStart.Hooked"
#define LITESTART_TOGGLE_MESSAGE L"LiteStart.Toggle"
#define LITESTART_UNHOOK_MESSAGE L"LiteStart.Unhook"
#define LITED_OPEN_START_MESSAGE L"LiteShell.OpenStart"
#define LITED_SNIP_MESSAGE L"LiteShell.SnipKey"
#define LITEHOOK_SNIP_PROPERTY L"LiteStart.SnipKey"     // on Shell_TrayWnd while LiteHook.dll can hand Win+Shift+S over
#define LITED_SNIP_PROPERTY L"LiteShell.TakesSnip"      // on Lited's window while it wants Win+Shift+S from LiteHook.dll

// Posted to LiteStart's menu window (class LiteStart.Menu) by Lited.
#define LITESTART_COMMAND_MESSAGE L"LiteStart.Command"
enum LiteStartCommand {
    LITESTART_CMD_OFF = 1,         // turn off and exit
    LITESTART_CMD_RELOAD = 3,      // read settings.ini and the shared look again
    LITESTART_CMD_RESET_USED = 4,  // forget the most used list
};

// LiteBar TAP window & properties inside Explorer.
#define LITEBAR_TAP_WINDOW_CLASS L"LiteBar.Tap"
#define LITEBAR_TAP_APPLY_MSG (WM_APP + 1)
#define LITEBAR_STATE_PROPERTY L"LiteBar.State"
enum LiteBarState {
    LITEBAR_STATE_NONE = 0,         // not loaded: Windows' own look
    LITEBAR_STATE_APPLIED = 1,
    LITEBAR_STATE_PARTIAL = 2,      // applied, but part of the look is not supported on this Windows build
    LITEBAR_STATE_NEEDS_RESTART = 3,// an older copy is still loaded: the new one starts after Explorer restarts
};
