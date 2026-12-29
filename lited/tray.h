// Notification-area icon, notifications and the right-click menu.
#pragma once
#include <windows.h>

#define WM_LITESNIP_TRAY (WM_APP + 1)   // the icon's messages, NOTIFYICON_VERSION_4

enum TrayCommand {
    IDM_HUB = 1001,
    IDM_CAPTURE,
    IDM_RESTART,
    IDM_QUIT,
};

// Shows the icon, or updates it: for the taskbar's mode and size, and with a new tooltip when tip is not null.
void TraySet(HWND hwnd, const wchar_t* tip = nullptr);
// Updates only the tooltip text without reloading appearance settings or icon resources.
void TraySetTip(HWND hwnd, const wchar_t* tip);
void TrayRemove(HWND hwnd);

// Windows shows it as a notification; a click on it comes back as NIN_BALLOONUSERCLICK.
// flags: NIIF_INFO, NIIF_WARNING or NIIF_ERROR.
void TrayBalloon(HWND hwnd, DWORD flags, const wchar_t* title, const wchar_t* text);

struct TrayItem {
    UINT id;               // 0: a line
    wchar_t glyph;         // Segoe Fluent Icons; 0: LiteShell's own icon
    const wchar_t* text;   // with & before its access key
    const wchar_t* keys;   // shortcut, shown at the right
    bool disabled;
};

// Shows the menu at a screen position. The first item is the default one. Returns the chosen id or 0.
int TrayMenu(HWND hwnd, const TrayItem* items, int count, POINT at);
// Lited's window passes WM_MEASUREITEM and WM_DRAWITEM here.
void TrayMeasureItem(MEASUREITEMSTRUCT* m);
void TrayDrawItem(const DRAWITEMSTRUCT* d);
