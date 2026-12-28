// The Win key and the Start button, through LiteHook.dll.
#include "ui.h"

void DropInjection() {
  if (g.inject) UnhookWindowsHookEx(g.inject);
  if (g.dll) FreeLibrary(g.dll);
  g.inject = nullptr, g.dll = nullptr;
}

void Inject() {  // loads LiteHook.dll into explorer's taskbar thread
  HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
  if (GetPropW(tray, L"LiteStart.Hooked")) return LOG(L"inject: explorer has the hook already");  // a second copy from another path can crash it
  DWORD pid = 0;
  const DWORD thread = tray ? GetWindowThreadProcessId(tray, &pid) : 0;
  wchar_t path[MAX_PATH];
  DWORD size = MAX_PATH;
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  const bool explorer = process && QueryFullProcessImageNameW(process, 0, path, &size) && !_wcsicmp(wcsrchr(path, L'\\') + 1, L"explorer.exe");
  if (process) CloseHandle(process);
  if (!explorer || g.inject) return LOG(L"inject: %s", g.inject ? L"already injecting" : L"the taskbar is not explorer's");  // another shell, or already injecting
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  wcscpy_s(wcsrchr(path, L'\\') + 1, MAX_PATH - (wcsrchr(path, L'\\') + 1 - path), L"LiteHook.dll");
  // Mapped only to hand its hook procedure to Windows; the DLL runs in explorer, never here.
  g.dll = LoadLibraryExW(path, nullptr, DONT_RESOLVE_DLL_REFERENCES);
  auto proc = g.dll ? reinterpret_cast<HOOKPROC>(GetProcAddress(g.dll, "HookInject")) : nullptr;
  g.inject = proc ? SetWindowsHookExW(WH_GETMESSAGE, proc, g.dll, thread) : nullptr;
  LOG(L"inject %s into explorer (pid %lu, thread %lu): dll %p, hook %p, error %lu", path, pid, thread, g.dll, g.inject, g.inject ? 0 : GetLastError());
  if (g.inject) PostMessageW(tray, WM_NULL, 0, 0);  // the hook runs on the next message
  else if (g.dll) FreeLibrary(g.dll), g.dll = nullptr;
}

// The DLL pins itself in explorer, then posts WM_CLEAR to this window so the injection hook can go.
static LRESULT CALLBACK HookWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_CLEAR && g.inject) {
    LOG(L"the hook is in explorer; injection hook removed");
    DropInjection();
    return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

void Hook() {
  if (!g.hookWnd) {
    WNDCLASSW hc{};
    hc.lpfnWndProc = HookWndProc;
    hc.hInstance = GetModuleHandleW(nullptr);
    hc.lpszClassName = L"LiteStart.HookWindow";  // the name the DLL looks for
    RegisterClassW(&hc);  // fails harmlessly when already registered
    g.hookWnd = CreateWindowExW(WS_EX_TOOLWINDOW, hc.lpszClassName, nullptr, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, hc.hInstance, nullptr);
    ChangeWindowMessageFilterEx(g.hookWnd, WM_CLEAR, MSGFLT_ALLOW, nullptr);
  }
  Inject();
}

// Enabled on: block the stock Start and search hosts (one admin prompt); main() then hooks explorer.
// Enabled off: unblock them, unhook and exit. Windows starts its own menu again on the next Win key press.
void SetEnabled(bool on) {
  LOG(L"Enabled %s", on ? L"on" : L"off");
  if (!RunElevated(on ? L"-stock off" : L"-stock on")) {
    MessageBoxW(nullptr, on ? L"LiteStart needs administrator rights to turn off the Windows Start menu and search hosts."
                            : L"LiteStart needs administrator rights to turn the Windows Start menu and search hosts back on.",
                L"LiteStart", MB_ICONWARNING);
    return;
  }
  g.set.enabled = on;
  if (!SaveEnabled(on)) LOG(L"could not write enabled=%d to settings.ini", on);
  if (on) return;
  Unhook();
  if (!StockMenuPresent())
    MessageBoxW(nullptr, L"Windows' own Start menu files are missing on this PC, so the Start button does nothing until LiteStart is enabled again.",
                L"LiteStart", MB_ICONINFORMATION);
  if (g.hwnd) DestroyWindow(g.hwnd);
}
