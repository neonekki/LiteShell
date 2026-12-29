// Capture hotkey:
//   1. RegisterHotKey (zero hooks, zero extra threads) for any free shortcut.
//   2. Explorer WM_HOTKEY forwarding via LiteHook.dll for Win+Shift+S when LiteStart is running (zero global key hook).
//   3. Fast-path WH_KEYBOARD_LL fallback when takeover is enabled and 1 & 2 cannot claim the shortcut.
#include "hotkey.h"

// Marks key events Lited injects itself, so the hook lets them through untouched.
static const ULONG_PTR kInjectTag = 0x4C495445;   // "LITE"
// Unassigned virtual key. Pressing it between Win down and Win up stops Windows from
// treating the Win release as a lone tap (which opens Start), and the same for Alt (menu bar).
static const WORD kDummyVk = 0xE8;

static HHOOK g_hook;
static volatile LONG g_hookActive;
static HANDLE g_thread;     // runs the hook; null when there is none
static DWORD g_threadId, g_hookError;
static HWND g_target;
static bool g_registered, g_inExplorer;
static UINT g_mods, g_vk;

static bool g_swallowing;   // the trigger key went down inside the combo; swallow until it goes up
static bool g_comboUsed;    // inject the dummy key before Win or Alt goes up
static BYTE g_modKeys;      // fast-path hint: bits 0..7 = LWin, RWin, LShift, RShift, LCtrl, RCtrl, LAlt, RAlt

static bool KeyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

static UINT HintMods()
{
    UINT m = 0;
    if (g_modKeys & 0x03) m |= MOD_WIN;
    if (g_modKeys & 0x0C) m |= MOD_SHIFT;
    if (g_modKeys & 0x30) m |= MOD_CONTROL;
    if (g_modKeys & 0xC0) m |= MOD_ALT;
    return m;
}

// Asked from Windows only when the hint matches g_mods (so normal typing & WASD gaming make zero syscalls).
// Resyncs g_modKeys so a missed key-up on the lock screen (Win+L) or UAC self-heals on the first check.
static UINT SyncModKeys()
{
    BYTE k = 0;
    if (KeyDown(VK_LWIN)) k |= 0x01;
    if (KeyDown(VK_RWIN)) k |= 0x02;
    if (KeyDown(VK_LSHIFT)) k |= 0x04;
    if (KeyDown(VK_RSHIFT)) k |= 0x08;
    if (KeyDown(VK_LCONTROL)) k |= 0x10;
    if (KeyDown(VK_RCONTROL)) k |= 0x20;
    if (KeyDown(VK_LMENU)) k |= 0x40;
    if (KeyDown(VK_RMENU)) k |= 0x80;
    g_modKeys = k;
    return HintMods();
}

static void SendDummyKey()
{
    INPUT in[2] = {};
    for (int i = 0; i < 2; i++) {
        in[i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = kDummyVk;
        in[i].ki.dwFlags = i ? KEYEVENTF_KEYUP : 0;
        in[i].ki.dwExtraInfo = kInjectTag;
    }
    SendInput(2, in, sizeof(INPUT));
}

// Runs on every key event in the session when the fallback hook is active. No allocation, no I/O, no waiting,
// and zero syscalls unless the trigger key is pressed while all required modifiers appear held.
static LRESULT CALLBACK HookProc(int code, WPARAM wp, LPARAM lp)
{
    if (code != HC_ACTION) return CallNextHookEx(g_hook, code, wp, lp);
    const KBDLLHOOKSTRUCT* k = (const KBDLLHOOKSTRUCT*)lp;
    if (k->dwExtraInfo == kInjectTag) return CallNextHookEx(g_hook, code, wp, lp);

    const bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
    const DWORD vk = k->vkCode;
    switch (vk) {
    case VK_LWIN:
        if (down) g_modKeys |= 0x01; else g_modKeys &= ~0x01;
        if (!down && g_comboUsed) { SendDummyKey(); g_comboUsed = KeyDown(VK_RWIN); }
        break;
    case VK_RWIN:
        if (down) g_modKeys |= 0x02; else g_modKeys &= ~0x02;
        if (!down && g_comboUsed) { SendDummyKey(); g_comboUsed = KeyDown(VK_LWIN); }
        break;
    case VK_LSHIFT:
        if (down) g_modKeys |= 0x04; else g_modKeys &= ~0x04;
        break;
    case VK_RSHIFT:
        if (down) g_modKeys |= 0x08; else g_modKeys &= ~0x08;
        break;
    case VK_LCONTROL:
        if (down) g_modKeys |= 0x10; else g_modKeys &= ~0x10;
        break;
    case VK_RCONTROL:
        if (down) g_modKeys |= 0x20; else g_modKeys &= ~0x20;
        break;
    case VK_LMENU:
        if (down) g_modKeys |= 0x40; else g_modKeys &= ~0x40;
        if (!down && g_comboUsed) { SendDummyKey(); g_comboUsed = KeyDown(VK_RMENU); }
        break;
    case VK_RMENU:
        if (down) g_modKeys |= 0x80; else g_modKeys &= ~0x80;
        if (!down && g_comboUsed) { SendDummyKey(); g_comboUsed = KeyDown(VK_LMENU); }
        break;
    default:
        if (vk == g_vk) {
            if (down) {
                if ((HintMods() & g_mods) == g_mods && SyncModKeys() == g_mods) {
                    if (!g_swallowing) PostMessageW(g_target, WM_LITESNIP_TRIGGER, 0, 0);   // auto-repeat posts once
                    g_swallowing = true;
                    g_comboUsed = (g_mods & (MOD_WIN | MOD_ALT)) != 0;
                    return 1;
                }
            } else if (g_swallowing) {
                g_swallowing = false;
                return 1;
            }
        }
        break;
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}

// Windows holds back every key on the PC until this thread has looked at it, so it does nothing else.
static DWORD WINAPI HookThread(void* ready)
{
    MSG m;
    PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE);   // makes the queue that HotkeyDisarm posts to
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    SyncModKeys();
    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, GetModuleHandleW(nullptr), 0);
    g_hookError = g_hook ? 0 : GetLastError();
    InterlockedExchange(&g_hookActive, g_hook ? 1 : 0);
    SetEvent((HANDLE)ready);
    if (!g_hook) return 0;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {}
    UnhookWindowsHookEx(g_hook);
    g_hook = nullptr;
    InterlockedExchange(&g_hookActive, 0);
    return 0;
}

static bool StartHook()
{
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_swallowing = g_comboUsed = false;
    g_modKeys = 0;
    g_hookError = 0;
    if (ready) g_thread = CreateThread(nullptr, 64 * 1024, HookThread, ready, STACK_SIZE_PARAM_IS_A_RESERVATION, &g_threadId);
    if (!g_thread) g_hookError = GetLastError();
    else WaitForSingleObject(ready, INFINITE);
    if (ready) CloseHandle(ready);
    if (!g_hookError) return true;
    if (g_thread) CloseHandle(g_thread);
    g_thread = nullptr;
    return false;
}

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
    if (IsWindowsSnipHotkey(spec)) {
        HWND bar = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (bar && GetPropW(bar, LITEHOOK_SNIP_PROPERTY) && SetPropW(hwnd, LITED_SNIP_PROPERTY, (HANDLE)1)) {
            g_inExplorer = true;
            return ARM_OK;
        }
    }
    g_target = hwnd;
    g_mods = spec->mods;
    g_vk = spec->vk;
    if (StartHook()) return ARM_OK;
    *win32Error = g_hookError;
    return ARM_HOOK_FAILED;
}

void HotkeyDisarm(HWND hwnd)
{
    if (g_registered) UnregisterHotKey(hwnd, LITESNIP_HOTKEY_ID);
    if (g_inExplorer) RemovePropW(hwnd, LITED_SNIP_PROPERTY);
    if (g_thread) {
        PostThreadMessageW(g_threadId, WM_QUIT, 0, 0);
        WaitForSingleObject(g_thread, 2000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    g_registered = g_inExplorer = g_swallowing = g_comboUsed = false;
    InterlockedExchange(&g_hookActive, 0);
    g_modKeys = 0;
}

bool HotkeyHasHook() { return InterlockedCompareExchange(&g_hookActive, 0, 0) != 0; }

bool HotkeyTakenOver() { return g_inExplorer || HotkeyHasHook(); }

const wchar_t* HotkeyHow()
{
    return g_registered ? L"RegisterHotKey" : g_inExplorer ? L"through LiteHook.dll" : HotkeyHasHook() ? L"keyboard hook" : L"none";
}
