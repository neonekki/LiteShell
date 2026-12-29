// Arms the capture hotkey with the lightest method that works:
//   1. RegisterHotKey. Kernel shortcut with zero hooks and zero extra threads.
//   2. Win+Shift+S belongs to Explorer. While LiteStart has LiteHook.dll in Explorer, the DLL forwards only Explorer's WM_HOTKEY.
//   3. Fast-path WH_KEYBOARD_LL hook on a dedicated thread when takeover is enabled and 1 & 2 are unavailable (e.g. Win+Shift+S
//      without LiteStart, or a shortcut already taken by another app).
// 1 delivers WM_HOTKEY (id 1), 2 delivers LITED_SNIP_MESSAGE, 3 delivers WM_LITESNIP_TRIGGER, all to Lited's window.
#pragma once
#include <windows.h>
#include "protocol.h"
#include "common/hotkey_spec.h"

#define WM_LITESNIP_TRIGGER (WM_APP + 2)
#define LITESNIP_HOTKEY_ID 1

enum HotkeyArmResult {
    ARM_OK,
    ARM_TAKEN,         // RegisterHotKey: ERROR_HOTKEY_ALREADY_REGISTERED or another failure
    ARM_HOOK_FAILED,   // the keyboard hook could not be set
};

// takeover: override Windows (Win+Shift+S) or another app when RegisterHotKey fails (2 and 3).
HotkeyArmResult HotkeyArm(HWND hwnd, const HotkeySpec* spec, bool takeover, DWORD* win32Error);
void HotkeyDisarm(HWND hwnd);
bool HotkeyTakenOver();   // armed by 2 or 3
bool HotkeyHasHook();     // armed by 3 (WH_KEYBOARD_LL active: do not evict working set)
const wchar_t* HotkeyHow();   // for the log
