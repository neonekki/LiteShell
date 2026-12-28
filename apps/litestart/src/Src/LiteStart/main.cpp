// LiteStart: the resident Start menu process. This file only starts it.
// LiteStart puts its small hook, LiteHook.dll (litehook.cpp), into explorer.exe, which then sends the Win key and Start button here.
// `-enable` and `-disable`: turn LiteStart on, or off for good (Lited and setup use them). `-hooked`: the DLL is already there (it
// started this copy), so this one never asks for admin and never touches explorer. `-show`: open once loaded.
// `-quit` closes the running copy. `-selftest`: the exit code is the number of failed checks.
#include "ui.h"
#include "appid.h"
#include <DispatcherQueue.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <winrt/Windows.System.h>

// Crashes end up in the log: the exception and the module offset where it happened (match it against LiteStart.pdb).
static LONG WINAPI Crashed(EXCEPTION_POINTERS* e) {
  void* at = e->ExceptionRecord->ExceptionAddress;
  HMODULE m = nullptr;
  wchar_t name[MAX_PATH] = L"?";
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(at), &m))
    GetModuleFileNameW(m, name, MAX_PATH);
  LOG(L"crash: exception 0x%08lX at %s+0x%llX", e->ExceptionRecord->ExceptionCode, name,
      static_cast<unsigned long long>(static_cast<char*>(at) - reinterpret_cast<char*>(m)));
  return EXCEPTION_CONTINUE_SEARCH;
}

static float LargestScale() {
  float best = 1;
  EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM p) {
        UINT dpi = 96, dpiY;
        GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dpi, &dpiY);
        auto& best = *reinterpret_cast<float*>(p);
        best = std::max(best, dpi / 96.f);
        return TRUE;
      }, LPARAM(&best));
  return best;
}

static void MakeWindow(HINSTANCE inst) {
  WNDCLASSW wc{};
  wc.style = CS_DBLCLKS;
  wc.lpfnWndProc = WndProc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = L"LiteStart.Menu";
  RegisterClassW(&wc);
  g.hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"Start", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, inst, nullptr);
  winrt::check_bool(g.hwnd);
  BOOL on = TRUE;
  DwmSetWindowAttribute(g.hwnd, 17 /* DWMWA_USE_HOSTBACKDROPBRUSH */, &on, sizeof on);
  DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_DONOTROUND;  // the panel draws its own, inside the shadow's room
  DwmSetWindowAttribute(g.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof corners);
  COLORREF none = DWMWA_COLOR_NONE;
  DwmSetWindowAttribute(g.hwnd, DWMWA_BORDER_COLOR, &none, sizeof none);
  g.edit = CreateWindowExW(0, L"EDIT", nullptr, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, g.hwnd, nullptr, inst, nullptr);
  SendMessageW(g.edit, EM_LIMITTEXT, 200, 0);
  g.editProc = WNDPROC(SetWindowLongPtrW(g.edit, GWLP_WNDPROC, LONG_PTR(EditProc)));
  for (auto name : {L"LiteStart.Toggle", L"LiteStart.Command"})  // Lited and explorer run unelevated
    ChangeWindowMessageFilterEx(g.hwnd, RegisterWindowMessageW(name), MSGFLT_ALLOW, nullptr);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int) {
  LiteSetAppId();  // one Task Manager group with Lited
  SetUnhandledExceptionFilter(Crashed);
  std::set_terminate([] {
    if (std::current_exception()) LogError(L"the program, unhandled");
    else LOG(L"crash: terminated");
    std::abort();
  });
  {
    wchar_t build[16] = L"?", exe[MAX_PATH] = L"?";
    DWORD size = sizeof build, ubr = 0, ubrSize = sizeof ubr;
    constexpr wchar_t kNt[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    RegGetValueW(HKEY_LOCAL_MACHINE, kNt, L"CurrentBuild", RRF_RT_REG_SZ, nullptr, build, &size);
    RegGetValueW(HKEY_LOCAL_MACHINE, kNt, L"UBR", RRF_RT_REG_DWORD, nullptr, &ubr, &ubrSize);
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    LOG(L"LiteStart %s on Windows build %s.%lu: %s %s", LITESTART_VERSION, build, ubr, exe, cmd);
  }
  if (wcsstr(cmd, L"-selftest")) return SelfCheck() + PinsSelfCheck();
  if (wcsstr(cmd, L"-stock off")) return Stock(false);  // run elevated by SetEnabled
  if (wcsstr(cmd, L"-stock defer")) return Stock(false, false);  // run by setup
  if (wcsstr(cmd, L"-stock on")) return Stock(true);
  // Instant open: Windows slows windowless background processes (EcoQoS). The menu must answer the Win key at full speed.
  PROCESS_POWER_THROTTLING_STATE eco{PROCESS_POWER_THROTTLING_CURRENT_VERSION,
                                     PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION, 0};
  SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &eco, sizeof eco);
  SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
  const bool quit = wcsstr(cmd, L"-quit") != nullptr, hooked = wcsstr(cmd, L"-hooked") != nullptr;
  g.showOnLoad = wcsstr(cmd, L"-show") != nullptr;
  CreateMutexW(nullptr, FALSE, L"LiteStart.Instance");
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    const HWND other = FindWindowW(L"LiteStart.Menu", nullptr);
    LOG(L"already running, exiting%s", other ? L"" : L"; no menu window yet");
    if (other && quit) PostMessageW(other, WM_CLOSE, 0, 0);
    return 0;
  }
  if (quit) return 0;
  try {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    g.set = LoadSettings();
    if (!hooked) {
      if (wcsstr(cmd, L"-disable")) return g.set.enabled ? SetEnabled(false) : void(), 0;
      if (wcsstr(cmd, L"-enable") && !g.set.enabled) SetEnabled(true);
      if (!g.set.enabled) return LOG(L"turned off, exiting"), 0;
    }
    DispatcherQueueOptions opts{sizeof opts, DQTYPE_THREAD_CURRENT, DQTAT_COM_STA};
    winrt::Windows::System::DispatcherQueueController queue{nullptr};
    winrt::check_hresult(CreateDispatcherQueueController(opts, reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(winrt::put_abi(queue))));
    SetSearchOptions(g.set);
    LoadLook();
    GfxInit();
    MakeWindow(inst);
    Connect();
    g.user = UserName();
    g.avatar = UserPicture();
    // Icons load once and are drawn 24 DIPs large. Above 48 px the shell keeps its 256 px icon list in this process: 23 MB for 134 apps.
    if (const float scale = LargestScale(); scale > 2) g.iconPx = int(std::ceil(24 * scale));
    WatchApps();
    StartLoad();
    Background(LoadCommands);
    LOG(L"ready; stock blocked %d, %s", StockBlocked(), hooked ? L"hook already in explorer" : L"hooking now");
    if (!hooked) {
      if (!StockBlocked()) RunElevated(L"-stock off");  // the installer's admin prompt was refused, or the block was removed
      Hook();
    }
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    // Exit now: static Composition objects outliving the dispatcher queue could hang teardown, and settings are already saved.
    ExitProcess(0);
  } catch (...) {
    LogError(L"starting");
    return 1;
  }
}
