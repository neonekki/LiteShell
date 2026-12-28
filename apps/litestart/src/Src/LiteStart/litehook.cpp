// LiteHook.dll: the only LiteStart code that runs inside explorer.exe. LiteStart.exe injects it into the taskbar thread with a
// WH_GETMESSAGE hook (HookInject). Inside explorer it:
// - stops twinui.dll registering the Win and Ctrl+Esc shell hotkeys, so Windows sends Progman WM_SYSCOMMAND SC_TASKLIST instead;
// - eats that message on Progman's thread and toggles LiteStart (the Win key);
// - eats left clicks on each taskbar's Start button and toggles LiteStart on release. The button never sees the press, so it
//   plays no click animation; its hover highlight stays. The stock menu never starts (issue #5).
// - catches touch, pen and keyboard presses of the button where Windows opens the stock menu: a message the button posts to
//   Progman (kStartClick, build 26300);
// - hands Win+Shift+S, which explorer owns, to Lited while screenshots want it, so Lited needs no keyboard hook.
// Explorer never waits on LiteStart: it posts one message, or starts LiteStart.exe when the menu window is missing.
// What it sets up and what fails goes to %LOCALAPPDATA%\LiteStart\litestart.log (litelog.h).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include <wchar.h>
#include "litelog.h"

#define LOG(...) LiteLog(L"hook", __VA_ARGS__)

static HMODULE g_self;
static HHOOK g_prog, g_mouse, g_bar;
static void** g_slot;  // twinui's import of ShellRegisterHotKey, while patched
static FARPROC g_real;  // user32's ShellRegisterHotKey
static bool g_on;
static HWND g_startDown;  // taskbar whose Start button got the eaten left button down (taskbar thread only)
static HANDLE g_dropped;  // set once DropStartKeys has run on its thread
static HANDLE g_starter;  // the thread starting LiteStart
// The last press, noted on the taskbar's thread and used on Progman's too.
static SRWLOCK g_press = SRWLOCK_INIT;
static HWND g_down;     // taskbar that got the last left button down
static bool g_openAtDown;
static ULONGLONG g_downAt;  // tick of the press g_down and g_openAtDown belong to
static wchar_t const* g_lastVia;  // route of the last Start button toggle
static ULONGLONG g_lastStart;  // its tick
// Posted to Progman by the Start button, after its own press animation (wParam 1; build 26300).
constexpr UINT kStartClick = WM_USER + 0x133;
static UINT g_toggleMsg, g_unhookMsg, g_snipMsg;
constexpr wchar_t kProp[] = L"LiteStart.Hooked";  // on Shell_TrayWnd: one copy of the hook per explorer
constexpr wchar_t kSnipProp[] = L"LiteStart.SnipKey";  // on Shell_TrayWnd: Win+Shift+S can go to Lited from here

static bool Patch(void** slot, void* to) {
  DWORD old;
  if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) return LOG(L"import at %p is not writable, error %lu", slot, GetLastError()), false;
  InterlockedExchangePointer(slot, to);
  VirtualProtect(slot, sizeof *slot, old, &old);
  return true;
}

// ---- the Win key: twinui registers it with user32's ShellRegisterHotKey (ordinal 2671, not exported by name)

using RegisterFn = BOOL(WINAPI*)(HWND, int, UINT, UINT, HWND);
static BOOL WINAPI NoStartKeys(HWND hwnd, int id, UINT mods, UINT vk, HWND target) {
  if ((mods == MOD_WIN && vk == 0) || (mods == MOD_CONTROL && vk == VK_ESCAPE)) return FALSE;  // Win alone, Ctrl+Esc
  return reinterpret_cast<RegisterFn>(g_real)(hwnd, id, mods, vk, target);
}
static void NTAPI DropStartKeys(ULONG_PTR) {  // runs on the thread that registered them: ids 1 and 2 are Win and Ctrl+Esc
  const BOOL win = UnregisterHotKey(nullptr, 1), ctrlEsc = UnregisterHotKey(nullptr, 2);
  LOG(L"stock Win and Ctrl+Esc hotkeys dropped: %d %d", win, ctrlEsc);
  SetEvent(g_dropped);
}

// The IAT slot through which `module` calls `ordinal` of `dll`, from the normal or the delay-load import table.
static void** ImportSlot(HMODULE module, char const* dll, WORD ordinal) {
  auto base = reinterpret_cast<BYTE*>(module);
  auto& dirs = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew)->OptionalHeader.DataDirectory;
  auto find = [&](DWORD nameRva, DWORD iatRva, DWORD intRva) -> void** {
    if (!iatRva || !intRva || _stricmp(reinterpret_cast<char*>(base + nameRva), dll)) return nullptr;
    auto names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + intRva);
    auto slots = reinterpret_cast<void**>(base + iatRva);
    for (; names->u1.AddressOfData; ++names, ++slots)
      if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) && IMAGE_ORDINAL(names->u1.Ordinal) == ordinal) return slots;
    return nullptr;
  };
  if (DWORD rva = dirs[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress)
    for (auto d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + rva); d->Name; ++d)
      if (auto s = find(d->Name, d->FirstThunk, d->OriginalFirstThunk)) return s;
  if (DWORD rva = dirs[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT].VirtualAddress)
    for (auto d = reinterpret_cast<IMAGE_DELAYLOAD_DESCRIPTOR*>(base + rva); d->DllNameRVA; ++d)
      if (auto s = find(d->DllNameRVA, d->ImportAddressTableRVA, d->ImportNameTableRVA)) return s;
  return nullptr;
}

// ---- telling LiteStart

// Without Lited: the DLL starts LiteStart itself, on a thread of its own, since starting a program can take long.
static DWORD WINAPI StartLiteStart(void*) {
  wchar_t exe[MAX_PATH], cmd[MAX_PATH + 24] = L"\"";
  const DWORD n = GetModuleFileNameW(g_self, exe, MAX_PATH);
  wchar_t* slash = wcsrchr(exe, L'\\');
  if (!n || n == MAX_PATH || !slash || wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - exe), L"LiteShell.exe")) return LOG(L"toggle: no LiteShell.exe path"), 0;
  wcscat_s(cmd, exe);
  wcscat_s(cmd, L"\" -hooked -show");  // opens once loaded
  STARTUPINFOW si{sizeof si};
  PROCESS_INFORMATION pi;
  if (CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
    LOG(L"toggle: LiteStart was not running, started %s (pid %lu)", exe, pi.dwProcessId);
    CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
  } else {
    LOG(L"toggle: LiteStart was not running, starting %s failed, error %lu", exe, GetLastError());
  }
  return 0;
}

// wParam bit 0: opened by the keyboard. Bit 1: the menu was open when the Start button was pressed, so the press closed it.
static void Toggle(HWND taskbar, WPARAM how) {
  HWND menu = FindWindowW(L"LiteStart.Menu", nullptr), lited = FindWindowW(L"LiteShell.Lited", nullptr);
  DWORD pid = 0;
  if (menu && !(lited && IsHungAppWindow(menu))) {
    GetWindowThreadProcessId(menu, &pid);
    AllowSetForegroundWindow(pid);  // explorer owns the input, so it can let the menu take focus
    const BOOL ok = PostMessageW(menu, g_toggleMsg, how, LPARAM(taskbar));
    if (!ok) LOG(L"toggle %llu not posted to LiteStart (pid %lu), error %lu", static_cast<unsigned long long>(how), pid, GetLastError());  // LiteStart logs the others
    return;
  }
  // Under LiteShell, Lited starts it (and ends one that hangs), so LiteStart stays Lited's child (one group in Task Manager).
  if (lited) {
    GetWindowThreadProcessId(lited, &pid);
    AllowSetForegroundWindow(pid);  // Lited passes it on to LiteStart, which opens the menu
    const BOOL ok = PostMessageW(lited, RegisterWindowMessageW(L"LiteShell.OpenStart"), how, 0);
    LOG(L"toggle: LiteStart %s, asked Lited (pid %lu): %d", menu ? L"hangs" : L"was not running", pid, ok);
    if (ok) return;
  }
  if (g_starter && WaitForSingleObject(g_starter, 0) == WAIT_TIMEOUT) return;  // already starting
  if (g_starter) CloseHandle(g_starter);
  AllowSetForegroundWindow(ASFW_ANY);
  g_starter = CreateThread(nullptr, 0, StartLiteStart, nullptr, 0, nullptr);
}

// LiteStart sets this property while the menu is open. Its window stays visible through the close animation, so
// IsWindowVisible would swallow a click made during it.
static bool MenuOpen() {
  HWND menu = FindWindowW(L"LiteStart.Menu", nullptr);
  return menu && GetPropW(menu, L"LiteStart.Open");
}

// The Start button was clicked (or tapped, or pressed with the keyboard), by any route.
static void StartPressed(wchar_t const* via) {
  const ULONGLONG now = GetTickCount64();
  AcquireSRWLockExclusive(&g_press);
  // one press can arrive by two routes; two clicks by the same route are two presses
  const bool same = via != g_lastVia && now - g_lastStart < 300;
  HWND bar = nullptr;
  bool open = false;
  if (!same) {
    g_lastStart = now, g_lastVia = via;
    if (now - g_downAt <= 1000) bar = g_down, open = g_openAtDown;  // an older taskbar press says nothing about this one
    g_down = nullptr;
  }
  ReleaseSRWLockExclusive(&g_press);
  if (same) return;
  if (!bar) open = MenuOpen();
  Toggle(bar ? bar : FindWindowW(L"Shell_TrayWnd", nullptr), open ? 2 : 0);
}

static void NotePress(HWND bar, bool open) {
  AcquireSRWLockExclusive(&g_press);
  g_down = bar, g_openAtDown = open, g_downAt = GetTickCount64();
  ReleaseSRWLockExclusive(&g_press);
}

// Tells Lited that Win+Shift+S can be taken here now, or no longer.
static void TellLited() {
  if (HWND lited = FindWindowW(L"LiteShell.Lited", nullptr)) PostMessageW(lited, g_snipMsg, 0, 0);
}

// ---- leaving explorer

static DWORD WINAPI Unload(void*) {
  HANDLE own[2];
  DWORD n = 0;
  if (g_dropped) own[n++] = g_dropped;
  if (g_starter) own[n++] = g_starter;
  if (n && WaitForMultipleObjects(n, own, TRUE, 10000) == WAIT_TIMEOUT) return LOG(L"staying loaded: a call into LiteHook is still waiting"), 0;
  Sleep(1000);  // lets hook calls already running on explorer's threads return before the code goes away
  LOG(L"unloaded");
  FreeLibraryAndExitThread(g_self, 0);
}
static void Leave() {
  if (!g_on) return;
  g_on = false;
  UnhookWindowsHookEx(g_prog);
  UnhookWindowsHookEx(g_mouse);
  UnhookWindowsHookEx(g_bar);
  if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr)) RemovePropW(tray, kSnipProp), RemovePropW(tray, kProp);
  TellLited();
  // The Win key opens Windows' own menu again: without its hotkey Windows sends SC_TASKLIST, which Progman handles.
  // Another program that chained after the patch still calls in here: then the DLL stays loaded.
  const bool chained = g_slot && !(*g_slot == reinterpret_cast<void*>(NoStartKeys) && Patch(g_slot, reinterpret_cast<void*>(g_real)));
  LOG(L"leaving explorer%s", chained ? L", staying loaded: twinui's import could not be restored" : L"");
  if (!chained) {
    g_slot = nullptr;
    if (HANDLE t = CreateThread(nullptr, 0, Unload, nullptr, 0, nullptr)) CloseHandle(t);
  }
}

// ---- hooks

static LRESULT CALLBACK ProgmanHook(int code, WPARAM wp, LPARAM lp) {
  if (code == HC_ACTION && wp == PM_REMOVE) {
    MSG* m = reinterpret_cast<MSG*>(lp);
    if (m->message == WM_SYSCOMMAND && (m->wParam & 0xfff0) == SC_TASKLIST) {  // the Win key or Ctrl+Esc
      m->message = WM_NULL;
      Toggle(FindWindowW(L"Shell_TrayWnd", nullptr), 1);
    } else if (m->message == kStartClick && m->hwnd == GetShellWindow()) {  // the Start button, by mouse, touch, pen or keyboard
      m->message = WM_NULL;
      StartPressed(L"Progman message");
    } else if (m->message == g_unhookMsg) {
      m->message = WM_NULL;
      Leave();
    }
  }
  return CallNextHookEx(nullptr, code, wp, lp);
}

// Explorer registered Win+Shift+S, so it arrives here as WM_HOTKEY. While Lited wants it, Windows' own tool stays closed.
static LRESULT CALLBACK BarHook(int code, WPARAM wp, LPARAM lp) {
  MSG* m = reinterpret_cast<MSG*>(lp);
  if (code == HC_ACTION && wp == PM_REMOVE && m->message == WM_HOTKEY && (LOWORD(m->lParam) & 0xf) == (MOD_WIN | MOD_SHIFT) && HIWORD(m->lParam) == 'S') {
    HWND lited = FindWindowW(L"LiteShell.Lited", nullptr);
    if (lited && GetPropW(lited, L"LiteShell.TakesSnip")) {
      DWORD pid = 0;
      GetWindowThreadProcessId(lited, &pid);
      AllowSetForegroundWindow(pid);  // Lited passes it on to the capture
      if (PostMessageW(lited, g_snipMsg, 1, 0)) m->message = WM_NULL;
    }
  }
  return CallNextHookEx(nullptr, code, wp, lp);
}

// Whether pt is on the Start button of a taskbar (screen pixels). The button is as thick as the bar, so only the bar's long side
// counts. A button at the end of the bar owns everything out to the screen's corner: a floating bar (LiteBar) moves it inward.
static bool OverStart(RECT const& bar, RECT const& start, POINT pt, int dpi) {
  if (IsRectEmpty(&start)) return false;
  const bool tall = bar.bottom - bar.top > bar.right - bar.left;
  const LONG at = tall ? pt.y : pt.x, first = tall ? bar.top : bar.left, last = tall ? bar.bottom : bar.right, corner = MulDiv(24, dpi, 96);
  LONG from = tall ? start.top : start.left, to = (tall ? start.bottom : start.right) + MulDiv(1, dpi, 96);  // the box is a pixel narrower than the XAML hit area
  if (from - first <= corner) from = first;
  if (last - to <= corner) to = last;
  return at >= from && at < to;
}

// The taskbar (main or secondary) hwnd belongs to, or null.
static HWND BarOf(HWND hwnd) {
  HWND bar = GetAncestor(hwnd, GA_ROOT);
  wchar_t cls[32];
  return bar && GetClassNameW(bar, cls, 32) && (!wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd")) ? bar : nullptr;
}

// The taskbar whose Start button is under pt, or null.
static HWND StartAt(HWND hwnd, POINT pt) {
  HWND bar = BarOf(hwnd);
  HWND start = bar ? FindWindowExW(bar, nullptr, L"Start", nullptr) : nullptr;  // the legacy button window tracks the XAML button's place
  RECT b, s;
  return start && GetWindowRect(bar, &b) && GetWindowRect(start, &s) && OverStart(b, s, pt, GetDpiForWindow(bar)) ? bar : nullptr;
}

// Eats left clicks on the Start buttons. Other presses on a taskbar pass through and are noted: a tap or pen press on Start
// arrives later by another route, after it has taken focus from an open LiteStart and closed it.
static LRESULT CALLBACK MouseHook(int code, WPARAM wp, LPARAM lp) {
  if (code == HC_ACTION) {
    const bool down = wp == WM_LBUTTONDOWN || wp == WM_NCLBUTTONDOWN || wp == WM_LBUTTONDBLCLK || wp == WM_NCLBUTTONDBLCLK;
    const bool up = g_startDown && (wp == WM_LBUTTONUP || wp == WM_NCLBUTTONUP);
    if (down) {
      auto* m = reinterpret_cast<MOUSEHOOKSTRUCT*>(lp);
      g_startDown = StartAt(m->hwnd, m->pt);
      if (HWND bar = g_startDown ? g_startDown : BarOf(m->hwnd)) NotePress(bar, MenuOpen());
      if (g_startDown) return 1;
    } else if (up) {
      auto* m = reinterpret_cast<MOUSEHOOKSTRUCT*>(lp);
      HWND bar = g_startDown;
      g_startDown = nullptr;
      if (StartAt(m->hwnd, m->pt) == bar) {  // released on the button: a click
        AcquireSRWLockExclusive(&g_press);
        g_down = bar, g_downAt = GetTickCount64();  // held long or short, it is one press
        ReleaseSRWLockExclusive(&g_press);
        StartPressed(L"mouse");
      }
      return 1;
    }
  }
  return CallNextHookEx(nullptr, code, wp, lp);
}

static void Enter() {
  wchar_t path[MAX_PATH] = L"?";
  GetModuleFileNameW(g_self, path, MAX_PATH);
  HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr), prog = GetShellWindow();
  if (!tray || !prog) return LOG(L"%s: no taskbar (%p) or Progman (%p) yet", path, tray, prog);
  if (HANDLE other = GetPropW(tray, kProp)) {  // another copy already runs in this explorer
    wchar_t otherPath[MAX_PATH] = L"?";
    GetModuleFileNameW(static_cast<HMODULE>(other), otherPath, MAX_PATH);
    if (GetPropW(tray, kSnipProp)) {
      if (!g_snipMsg) g_snipMsg = RegisterWindowMessageW(L"LiteShell.SnipKey");
      TellLited();
    }
    return LOG(L"%s %s not started: explorer already runs %s%s", LITEHOOK_VERSION, path, otherPath,
               other == g_self ? L"" : L" (an older copy: restart the PC to drop it)");
  }
  if (!LoadLibraryW(path)) return LOG(L"%s: pinning failed, error %lu", path, GetLastError());  // LiteStart removes the injection hook
  g_toggleMsg = RegisterWindowMessageW(L"LiteStart.Toggle");
  g_unhookMsg = RegisterWindowMessageW(L"LiteStart.Unhook");
  g_snipMsg = RegisterWindowMessageW(L"LiteShell.SnipKey");
  g_prog = SetWindowsHookExW(WH_GETMESSAGE, ProgmanHook, nullptr, GetWindowThreadProcessId(prog, nullptr));
  g_mouse = SetWindowsHookExW(WH_MOUSE, MouseHook, nullptr, GetCurrentThreadId());
  g_bar = SetWindowsHookExW(WH_GETMESSAGE, BarHook, nullptr, GetCurrentThreadId());
  g_on = true;
  SetPropW(tray, kProp, HANDLE(g_self));
  LOG(L"%s %s in explorer: Progman hook %p, mouse hook %p, taskbar hook %p", LITEHOOK_VERSION, path, g_prog, g_mouse, g_bar);
  if (g_bar && SetPropW(tray, kSnipProp, HANDLE(1))) TellLited();
  if (!g_prog) return;  // nothing here would answer the Win key, so Windows keeps it
  g_real = GetProcAddress(GetModuleHandleW(L"user32.dll"), MAKEINTRESOURCEA(2671));
  HMODULE twinui = GetModuleHandleW(L"twinui.dll");
  if (!g_real || !twinui || !(g_slot = ImportSlot(twinui, "user32.dll", 2671)))
    return LOG(L"Win key hotkey not patched: ShellRegisterHotKey %p, twinui %p, import %p", g_real, twinui, g_slot);
  if (!Patch(g_slot, reinterpret_cast<void*>(NoStartKeys))) return void(g_slot = nullptr);
  // twinui registered the keys at sign-in already: drop them on its own thread
  HWND shell = FindWindowW(L"ApplicationManager_ImmersiveShellWindow", nullptr);
  HANDLE t = shell ? OpenThread(THREAD_SET_CONTEXT, FALSE, GetWindowThreadProcessId(shell, nullptr)) : nullptr;
  if (g_dropped) CloseHandle(g_dropped);
  g_dropped = t ? CreateEventW(nullptr, TRUE, FALSE, nullptr) : nullptr;
  if (g_dropped && !QueueUserAPC(DropStartKeys, t, 0)) SetEvent(g_dropped);
  if (t) CloseHandle(t);
  LOG(L"Win key hotkey patched; immersive shell window %p, thread %s", shell, t ? L"queued" : L"not found");
}

// LiteStart.exe's injection hook on the taskbar thread. The first message sets everything up; then LiteStart is told to remove
// the hook (WM_CLEAR to its hook window), which may take a few more messages.
extern "C" __declspec(dllexport) LRESULT CALLBACK HookInject(int code, WPARAM wp, LPARAM lp) {
  if (code == HC_ACTION) {
    if (!g_on) Enter();  // also after a Leave() whose unload has not run yet: Enter pins the DLL again
    if (HWND w = FindWindowW(L"LiteStart.HookWindow", nullptr)) PostMessageW(w, WM_CLEAR, 0, 0);
  }
  return CallNextHookEx(nullptr, code, wp, lp);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
  if (reason == DLL_PROCESS_ATTACH) g_self = inst, DisableThreadLibraryCalls(inst);
  return TRUE;
}