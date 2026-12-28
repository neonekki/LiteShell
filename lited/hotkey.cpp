#include "hotkey.h"

// Marks key events LiteSnip injects itself, so the hook lets them through untouched.
static const ULONG_PTR kInjectTag = 0x4C495445;   // "LITE"
// Unassigned virtual key. Pressing it between Win down and Win up stops Windows from
// treating the Win release as a lone tap (which opens Start), and the same for Alt (menu bar).
static const WORD kDummyVk = 0xE8;

static HHOOK g_hook;
static HANDLE g_thread;     // runs the hook; null when there is none
static DWORD g_threadId, g_hookError;
static HWND g_target;
static bool g_registered, g_inExplorer;
static UINT g_mods, g_vk;

static bool g_swallowing;   // the trigger key went down inside the combo; swallow until it goes up
static bool g_comboUsed;    // inject the dummy key before Win or Alt goes up

static bool KeyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

// Asked from Windows at each press. A state tracked from the hook's own events goes wrong when a key goes up on
// the lock screen (Win+L), which the hook never sees: Win then counted as held.
static UINT CurrentMods()
{
    UINT m = 0;
    if (KeyDown(VK_LWIN) || KeyDown(VK_RWIN)) m |= MOD_WIN;
    if (KeyDown(VK_SHIFT)) m |= MOD_SHIFT;
    if (KeyDown(VK_CONTROL)) m |= MOD_CONTROL;
    if (KeyDown(VK_MENU)) m |= MOD_ALT;
    return m;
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

// Runs on every key event in the session. It only compares and posts: no allocation,
// no I/O, no waiting. Windows drops a hook that is slower than LowLevelHooksTimeout.
static LRESULT CALLBACK HookProc(int code, WPARAM wp, LPARAM lp)
{
    if (code != HC_ACTION) return CallNextHookEx(g_hook, code, wp, lp);
    const KBDLLHOOKSTRUCT* k = (const KBDLLHOOKSTRUCT*)lp;
    if (k->dwExtraInfo == kInjectTag) return CallNextHookEx(g_hook, code, wp, lp);

    bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
    DWORD vk = k->vkCode;
    switch (vk) {
    case VK_LWIN: case VK_RWIN: case VK_LMENU: case VK_RMENU:
        if (!down && g_comboUsed) {
            SendDummyKey();
            g_comboUsed = KeyDown(vk == VK_LWIN ? VK_RWIN : vk == VK_RWIN ? VK_LWIN : vk == VK_LMENU ? VK_RMENU : VK_LMENU);
        }
        break;
    default:
        if (vk == g_vk) {
            if (down && CurrentMods() == g_mods) {
                if (!g_swallowing) PostMessageW(g_target, WM_LITESNIP_TRIGGER, 0, 0);   // auto-repeat posts once
                g_swallowing = true;
                g_comboUsed = (g_mods & (MOD_WIN | MOD_ALT)) != 0;
                return 1;
            }
            if (!down && g_swallowing) {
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
    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, GetModuleHandleW(nullptr), 0);
    g_hookError = g_hook ? 0 : GetLastError();
    SetEvent((HANDLE)ready);
    if (!g_hook) return 0;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {}
    UnhookWindowsHookEx(g_hook);
    g_hook = nullptr;
    return 0;
}

static bool StartHook()
{
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_swallowing = g_comboUsed = false;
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
    HWND bar = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (bar && GetPropW(bar, LITEHOOK_SNIP_PROPERTY) && SetPropW(hwnd, LITED_SNIP_PROPERTY, (HANDLE)1)) {
        g_inExplorer = true;
        return ARM_OK;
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
        WaitForSingleObject(g_thread, 1000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    g_registered = g_inExplorer = false;
}

bool HotkeyTakenOver() { return g_inExplorer || g_thread; }

const wchar_t* HotkeyHow() { return g_registered ? L"RegisterHotKey" : g_inExplorer ? L"through LiteHook.dll" : L"keyboard hook"; }
