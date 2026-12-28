// Capture hotkey without any global keyboard hook (no WH_KEYBOARD_LL, no GetAsyncKeyState, no key scanning):
// - Non-reserved shortcuts use Windows' kernel RegisterHotKey directly.
// - Win+Shift+S is forwarded from Explorer's own WM_HOTKEY by LiteHook.dll when LiteStart is enabled.
#include "hotkey.h"

static bool g_registered, g_inExplorer;

HotkeyArmResult HotkeyArm(HWND hwnd, const HotkeySpec* spec, bool takeover, DWORD* win32Error)
{
    HotkeyDisarm(hwnd);
    *win32Error = 0;
    if (RegisterHotKey(hwnd, LITESNIP_HOTKEY_ID, spec->mods | MOD_NOREPEAT, spec->vk)) {
        g_registered = true;
        return ARM_OK;
    }
    *win32Error = GetLastError();
    if (!takeover) return ARM_TAKEN;
    HWND bar = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (bar && GetPropW(bar, LITEHOOK_SNIP_PROPERTY) && SetPropW(hwnd, LITED_SNIP_PROPERTY, (HANDLE)1)) {
        g_inExplorer = true;
        return ARM_OK;
    }
    return ARM_TAKEN;
}

void HotkeyDisarm(HWND hwnd)
{
    if (g_registered) UnregisterHotKey(hwnd, LITESNIP_HOTKEY_ID);
    if (g_inExplorer) RemovePropW(hwnd, LITED_SNIP_PROPERTY);
    g_registered = g_inExplorer = false;
}

bool HotkeyTakenOver() { return g_inExplorer; }

const wchar_t* HotkeyHow() { return g_registered ? L"RegisterHotKey" : g_inExplorer ? L"through LiteHook.dll" : L"none"; }
