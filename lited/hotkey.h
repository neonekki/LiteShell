// Arms the capture hotkey in the cheapest way that works:
//   1. RegisterHotKey. Nothing runs until the keys are pressed.
//   2. Win+Shift+S belongs to Explorer. While LiteStart has LiteHook.dll in there, the DLL hands the press over.
//   3. Without that DLL, a WH_KEYBOARD_LL hook that swallows Win+Shift+S before Windows sees it.
// 1 delivers WM_HOTKEY (id 1), 2 LITED_SNIP_MESSAGE, 3 WM_LITESNIP_TRIGGER, all to Lited's window.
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
