// Arms the capture hotkey with zero global keyboard hooks:
//   1. RegisterHotKey. Nothing runs until the exact shortcut is pressed.
//   2. Win+Shift+S belongs to Explorer. While LiteStart has LiteHook.dll in Explorer, the DLL forwards only Explorer's WM_HOTKEY.
// 1 delivers WM_HOTKEY (id 1), 2 delivers LITED_SNIP_MESSAGE, both to Lited's window.
#pragma once
#include <windows.h>
#include "common/hotkey_spec.h"

#define WM_LITESNIP_TRIGGER (WM_APP + 2)
#define LITESNIP_HOTKEY_ID 1

// Registered. LiteHook.dll posts it to Lited's window: wParam 1 = Win+Shift+S was pressed,
// 0 = the DLL came to Explorer or left it, so the hotkey must be armed again.
#define LITED_SNIP_MESSAGE L"LiteShell.SnipKey"
#define LITEHOOK_SNIP_PROPERTY L"LiteStart.SnipKey"     // on Shell_TrayWnd while LiteHook.dll can hand the press over
#define LITED_SNIP_PROPERTY L"LiteShell.TakesSnip"      // on Lited's window while it wants that

enum HotkeyArmResult {
    ARM_OK,
    ARM_TAKEN,         // RegisterHotKey: ERROR_HOTKEY_ALREADY_REGISTERED or another failure
    ARM_HOOK_FAILED,   // the keyboard hook could not be set
};

// takeover: Win+Shift+S may be taken from Windows (2 and 3).
HotkeyArmResult HotkeyArm(HWND hwnd, const HotkeySpec* spec, bool takeover, DWORD* win32Error);
void HotkeyDisarm(HWND hwnd);
bool HotkeyTakenOver();   // armed by 2 or 3
const wchar_t* HotkeyHow();   // for the log
