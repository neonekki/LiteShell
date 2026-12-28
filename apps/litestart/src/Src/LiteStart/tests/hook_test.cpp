// LiteHook test: runs the DLL's code outside explorer, against stand-ins for the taskbars, Progman, LiteStart and Lited.
// They live on a desktop of their own, so nothing shows and the real shell is never touched.
// Build and run from this folder's parent (x64 tools prompt):
//   cl /nologo /std:c++20 /EHsc /W4 /DUNICODE /D_UNICODE tests\hook_test.cpp user32.lib /link /NOIMPLIB /NOEXP && hook_test.exe <empty scratch folder>
#include "../litehook.cpp"
#include <stdio.h>
#include <initializer_list>

static int g_fail = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); g_fail++; } } while (0)

struct Got { UINT msg; WPARAM wp; LPARAM lp; int count; };  // the last interesting message a stand-in got
static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  auto got = reinterpret_cast<Got*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (got && (msg >= WM_USER || msg == WM_HOTKEY || msg == WM_CLEAR || msg == WM_SYSCOMMAND)) return *got = {msg, wp, lp, got->count + 1}, 0;
  return DefWindowProcW(hwnd, msg, wp, lp);
}
static HWND Make(wchar_t const* cls, Got* got = nullptr, RECT r = {}, HWND parent = nullptr) {
  WNDCLASSW wc{};
  wc.lpfnWndProc = Proc, wc.hInstance = GetModuleHandleW(nullptr), wc.lpszClassName = cls;
  RegisterClassW(&wc);
  HWND h = CreateWindowExW(0, cls, nullptr, parent ? WS_CHILD : WS_POPUP, r.left, r.top, r.right - r.left, r.bottom - r.top, parent, nullptr, wc.hInstance, nullptr);
  SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(got));
  return h;
}
static void Pump(DWORD ms = 100) {
  for (const ULONGLONG end = GetTickCount64() + ms; GetTickCount64() < end;) {
    MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
  }
}

// Progman and the immersive shell have threads of their own, as in explorer.
struct Side { wchar_t const* cls; HDESK desk; HANDLE ready; HWND hwnd; Got got; bool keys; };
static DWORD WINAPI SideThread(void* p) {
  auto& s = *static_cast<Side*>(p);
  SetThreadDesktop(s.desk);
  s.hwnd = Make(s.cls, &s.got);
  // stand for twinui's Win and Ctrl+Esc, which have ids 1 and 2
  if (s.keys) for (UINT i = 0; i < 2; i++) s.keys &= !!RegisterHotKey(nullptr, 1 + i, MOD_WIN | MOD_CONTROL | MOD_ALT | MOD_SHIFT, VK_F23 + i);
  SetEvent(s.ready);
  for (;;) {
    MsgWaitForMultipleObjectsEx(0, nullptr, INFINITE, QS_ALLINPUT, MWMO_ALERTABLE);
    for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&m);
  }
}

static LRESULT Mouse(WPARAM msg, HWND hwnd, LONG x, LONG y) {
  MOUSEHOOKSTRUCT m{{x, y}, hwnd, 0, 0};
  return MouseHook(HC_ACTION, msg, LPARAM(&m));
}
static bool Click(HWND hwnd, LONG x, LONG y) {
  const bool eaten = Mouse(WM_LBUTTONDOWN, hwnd, x, y) == 1;
  return (Mouse(WM_LBUTTONUP, hwnd, x, y) == 1) && eaten;
}

static BOOL WINAPI FakeRegister(HWND, int id, UINT, UINT, HWND) { return id; }

static void TestOverStart() {
  const RECT bottom{0, 1032, 1920, 1080}, left{0, 0, 62, 1080}, floating{8, 1024, 1912, 1072};
  auto on = [](RECT const& bar, RECT const& start, LONG x, LONG y, int dpi = 96) { return OverStart(bar, start, {x, y}, dpi); };
  // centered icons: only the button
  const RECT mid{700, 1032, 744, 1080};
  CHECK(!on(bottom, mid, 0, 1079) && !on(bottom, mid, 699, 1050) && on(bottom, mid, 700, 1050) && on(bottom, mid, 744, 1050) && !on(bottom, mid, 745, 1050));
  // icons on the left: out to the corner
  const RECT end{12, 1032, 56, 1080};
  CHECK(on(bottom, end, 0, 1079) && on(bottom, end, 56, 1032) && !on(bottom, end, 57, 1050) && !on(bottom, end, 1900, 1050));
  // right to left: the button is at the other end
  const RECT rtl{1864, 1032, 1907, 1080};
  CHECK(on(bottom, rtl, 1919, 1079) && !on(bottom, rtl, 1863, 1050) && !on(bottom, rtl, 0, 1079));
  // a taskbar on the side: the button is at the top, and the other icons below it are not Start
  const RECT top{0, 10, 62, 54}, center{0, 500, 62, 544};
  CHECK(on(left, top, 0, 0) && on(left, top, 61, 30) && !on(left, top, 30, 200) && !on(left, top, 30, 1079));
  CHECK(on(left, center, 5, 520) && !on(left, center, 5, 0) && !on(left, center, 5, 700));
  // LiteBar's floating bar at 150%: the margin to the button grows with the scale
  const RECT away{38, 1024, 90, 1072};
  CHECK(on(floating, away, 8, 1071, 144) && !on(floating, away, 8, 1071, 96) && !on(floating, away, 300, 1050, 144));
  CHECK(!on(bottom, {}, 0, 0));  // no button at all
}

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) return printf("needs an empty scratch folder\n"), 99;
  SetEnvironmentVariableW(L"LOCALAPPDATA", argv[1]);  // the log goes there
  g_self = GetModuleHandleW(nullptr);
  TestOverStart();

  HDESK desk = CreateDesktopW(L"LiteHookTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
  if (!desk || !SetThreadDesktop(desk)) return printf("no desktop of its own, error %lu\n", GetLastError()), 99;
  Side prog{L"Progman", desk, CreateEventW(nullptr, FALSE, FALSE, nullptr)}, shell{L"ApplicationManager_ImmersiveShellWindow", desk, CreateEventW(nullptr, FALSE, FALSE, nullptr)};
  shell.keys = true;
  for (Side* s : {&prog, &shell}) CreateThread(nullptr, 0, SideThread, s, 0, nullptr), WaitForSingleObject(s->ready, 5000);
  reinterpret_cast<BOOL(WINAPI*)(HWND)>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetShellWindow"))(prog.hwnd);
  CHECK(GetShellWindow() == prog.hwnd);
  CHECK(shell.keys);

  Got bar{}, second{}, menu{}, lited{}, inject{};
  HWND tray = Make(L"Shell_TrayWnd", &bar, {0, 1000, 1200, 1048});
  Make(L"Start", nullptr, {12, 0, 56, 48}, tray);
  SetWindowTextW(FindWindowExW(tray, nullptr, L"Start", nullptr), L"Start");
  HWND side = Make(L"Shell_SecondaryTrayWnd", &second, {1200, 0, 1262, 1000});
  Make(L"Start", nullptr, {0, 12, 62, 56}, side);
  HWND other = Make(L"SomeApp", nullptr, {0, 0, 400, 400}), icon = Make(L"Icon", nullptr, {100, 0, 140, 48}, tray);
  HWND start = Make(L"LiteStart.Menu", &menu);
  Make(L"LiteStart.HookWindow", &inject);

  // the first message of the taskbar's thread sets everything up
  LoadLibraryW(L"twinui.dll");
  void** slot = ImportSlot(GetModuleHandleW(L"twinui.dll"), "user32.dll", 2671);
  CHECK(slot);
  HookInject(HC_ACTION, PM_REMOVE, 0);
  Pump();
  CHECK(inject.msg == WM_CLEAR);
  CHECK(g_on && g_prog && g_mouse && g_bar && GetPropW(tray, kProp) && GetPropW(tray, kSnipProp));
  CHECK(slot && *slot == reinterpret_cast<void*>(NoStartKeys));
  CHECK(WaitForSingleObject(g_dropped, 2000) == WAIT_OBJECT_0);
  for (UINT i = 0; i < 2; i++) CHECK(RegisterHotKey(nullptr, 100 + i, MOD_WIN | MOD_CONTROL | MOD_ALT | MOD_SHIFT, VK_F23 + i) && UnregisterHotKey(nullptr, 100 + i));  // free again

  // only Win alone and Ctrl+Esc are kept from Windows
  FARPROC real = g_real;
  g_real = reinterpret_cast<FARPROC>(FakeRegister);
  CHECK(!NoStartKeys(nullptr, 7, MOD_WIN, 0, nullptr) && !NoStartKeys(nullptr, 7, MOD_CONTROL, VK_ESCAPE, nullptr));
  CHECK(NoStartKeys(nullptr, 7, MOD_WIN, 'S', nullptr) == 7 && NoStartKeys(nullptr, 7, MOD_CONTROL | MOD_SHIFT, VK_ESCAPE, nullptr) == 7);
  g_real = real;

  // the Win key
  PostMessageW(prog.hwnd, WM_SYSCOMMAND, SC_TASKLIST, 0);
  Pump();
  CHECK(menu.msg == g_toggleMsg && menu.wp == 1 && HWND(menu.lp) == tray && menu.count == 1 && !prog.got.count);
  PostMessageW(prog.hwnd, WM_SYSCOMMAND, SC_MONITORPOWER, 0);
  PostMessageW(prog.hwnd, WM_USER + 0x53, 1, 2);  // Progman's other messages stay its own
  Pump();
  CHECK(menu.count == 1 && prog.got.count == 2);

  // clicks: on the button, in the corner, on an icon, on another window, and released elsewhere
  menu = {};
  CHECK(Click(tray, 30, 1020) && Click(tray, 0, 1047));
  Pump();
  CHECK(menu.count == 2 && menu.wp == 0 && HWND(menu.lp) == tray);
  CHECK(!Click(icon, 120, 1020) && !Click(other, 30, 20));
  CHECK(Mouse(WM_LBUTTONDOWN, tray, 30, 1020) == 1 && Mouse(WM_LBUTTONUP, tray, 500, 1020) == 1);
  Pump();
  CHECK(menu.count == 2);
  CHECK(Click(side, 1230, 30) && Click(side, 1261, 0) && !Click(side, 1230, 500));  // a taskbar on the side of another screen
  Pump();
  CHECK(menu.count == 4 && HWND(menu.lp) == side);
  SetPropW(start, L"LiteStart.Open", HANDLE(1));
  Click(tray, 30, 1020);
  Pump();
  CHECK(menu.count == 5 && menu.wp == 2);  // it was open: the press closes it
  RemovePropW(start, L"LiteStart.Open");

  // touch, pen and keyboard reach the button without the mouse; right after a click they are the same press
  PostMessageW(prog.hwnd, kStartClick, 1, 0);
  Pump();
  CHECK(menu.count == 5);
  Pump(300);
  PostMessageW(prog.hwnd, kStartClick, 1, 0);
  Pump();
  CHECK(menu.count == 6 && menu.wp == 0 && prog.got.count == 2);

  // Win+Shift+S stays Windows' own until Lited asks for it
  const LPARAM snip = MAKELPARAM(MOD_WIN | MOD_SHIFT, 'S');
  bar = {};
  PostMessageW(tray, WM_HOTKEY, 1, snip);
  Pump();
  CHECK(bar.count == 1);
  HWND daemon = Make(L"LiteShell.Lited", &lited);
  PostMessageW(tray, WM_HOTKEY, 1, snip);
  Pump();
  CHECK(bar.count == 2 && !lited.count);
  SetPropW(daemon, L"LiteShell.TakesSnip", HANDLE(1));
  PostMessageW(tray, WM_HOTKEY, 1, snip);
  Pump();
  CHECK(bar.count == 2 && lited.count == 1 && lited.msg == g_snipMsg && lited.wp == 1);
  PostMessageW(tray, WM_HOTKEY, 2, MAKELPARAM(MOD_WIN, 'S'));  // every other hotkey passes
  Pump();
  CHECK(bar.count == 3 && lited.count == 1);

  // LiteStart is gone: Lited is asked, and without Lited the DLL starts it (there is no LiteShell.exe here)
  DestroyWindow(start);
  Click(tray, 30, 1020);
  Pump();
  CHECK(lited.count == 2 && lited.msg == RegisterWindowMessageW(L"LiteShell.OpenStart") && !g_starter);
  DestroyWindow(daemon);
  Click(tray, 30, 1020);
  CHECK(g_starter && WaitForSingleObject(g_starter, 5000) == WAIT_OBJECT_0);

  // leaving puts everything back
  lited = {};
  daemon = Make(L"LiteShell.Lited", &lited);
  PostMessageW(prog.hwnd, g_unhookMsg, 0, 0);
  Pump(300);
  CHECK(!g_on && !GetPropW(tray, kProp) && !GetPropW(tray, kSnipProp) && *slot == reinterpret_cast<void*>(real));
  CHECK(lited.count == 1 && lited.msg == g_snipMsg && lited.wp == 0);
  PostMessageW(prog.hwnd, WM_SYSCOMMAND, SC_MONITORPOWER, 0);
  Pump();
  CHECK(prog.got.msg == WM_SYSCOMMAND);

  printf(g_fail ? "%d failure(s)\n" : "hook_test: ok\n", g_fail);
  return g_fail;
}
