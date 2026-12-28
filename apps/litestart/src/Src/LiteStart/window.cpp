// The menu window: its messages, keys and mouse, building what it shows, opening and closing.
#include "ui.h"
#include <psapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <windows.ui.composition.interop.h>
#include "common/protocol.h"

State g;
float W, H;

static float2 s_built{};             // the size the layout was built for
constexpr UINT kTrimAfter = 1'000;   // ms closed before cold pages go back to Windows (keeps open path warm)
constexpr UINT kKeepDrawn = 15'000;  // ms after closing until visuals & WARP device are released completely
constexpr SIZE_T kWarmFloor = 6 << 20;  // private working set floor while warm
constexpr SIZE_T kColdFloor = 4 << 20;  // private working set floor once visuals are dropped

static SIZE_T PrivateMemory(SIZE_T* total = nullptr) {
  PROCESS_MEMORY_COUNTERS_EX2 m{sizeof m};
  if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m)) return 0;
  if (total) *total = m.WorkingSetSize;
  return m.PrivateWorkingSetSize;
}

static void CompactHeaps() {
  HEAP_OPTIMIZE_RESOURCES_INFORMATION all{HEAP_OPTIMIZE_RESOURCES_CURRENT_VERSION, 0};
  HeapSetInformation(nullptr, HeapOptimizeResources, &all, sizeof all);
  HeapCompact(GetProcessHeap(), 0);
}

// Trims private working set down to `floor` while keeping recently-touched open-path pages resident.
static void TrimWorkingSet(SIZE_T floor) {
  const HANDLE self = GetCurrentProcess();
  SIZE_T total = 0, mine = PrivateMemory(&total), keep = mine ? total : (16 << 20);
  for (int pass = 0; pass < 6 && (!mine || mine > floor + (512 << 10)); ++pass) {
    if (mine) keep = total > (mine - floor) ? total - (mine - floor) : (2 << 20);
    SetProcessWorkingSetSizeEx(self, 1 << 20, std::max<SIZE_T>(2 << 20, keep), QUOTA_LIMITS_HARDWS_MAX_ENABLE | QUOTA_LIMITS_HARDWS_MIN_DISABLE);
    if (!mine) break;
    mine = PrivateMemory(&total);
    keep = total;
  }
  if (!SetProcessWorkingSetSizeEx(self, keep, 512 << 20, QUOTA_LIMITS_HARDWS_MAX_DISABLE | QUOTA_LIMITS_HARDWS_MIN_DISABLE))
    SetProcessWorkingSetSizeEx(self, 1 << 20, keep, QUOTA_LIMITS_HARDWS_MAX_DISABLE | QUOTA_LIMITS_HARDWS_MIN_DISABLE);
}

void ScheduleTrim() {
  if (!g.shown && !g.closing && g.hwnd) SetTimer(g.hwnd, kTimerTrim, kTrimAfter, nullptr);
}

// ---- building

void Connect() {
  namespace desktop = ABI::Windows::UI::Composition::Desktop;
  g.comp = wuc::Compositor();
  winrt::check_hresult(g.comp.as<desktop::ICompositorDesktopInterop>()->CreateDesktopWindowTarget(
      g.hwnd, TRUE, reinterpret_cast<desktop::IDesktopWindowTarget**>(winrt::put_abi(g.target))));
}

static void Drop() {  // every visual, brush and surface
  if (g.target) g.target.Root(nullptr);
  g.root = g.slide = g.back = g.panel = g.front = nullptr;
  for (auto& page : g.pages) page = nullptr;
  g.hots.clear(), g.lists.clear();
  g.menu = {}, g.hover = {}, g.ringOut = {}, g.ringIn = {};
  g.over = {}, g.held = {}, g.ring = false;
  DropClassic(), DropBarView(), DropSearch(), DropControls(), DropPanel();
}

static float2 Size() {  // never larger than the work area
  const float2 want = Classic() ? ClassicSize() : BarSize();
  auto room = [](LONG px) { return std::floor(px / g.scale - 2 * gap::m); };
  return {std::min(want.x, room(g.work.right - g.work.left)), std::min(want.y, room(g.work.bottom - g.work.top))};
}

static void Build() {
  g.dirty = true;
  Drop();
  s_built = Size();
  W = s_built.x, H = s_built.y;
  g.at = Visible();
  BuildPanel();
  for (int p : {Home, Find}) g.pages[p].IsVisible(p == g.at);
  Classic() ? BuildClassic() : BuildBar();
  BuildFocus();
  ShowHots();
  g.dirty = g.outdated = false;
  UpdateField();
  UpdateResults();
  g.target.Root(g.root);
  const auto r = FieldText();  // where input methods open their window
  const int room = Room(), h = std::lround(20 * textScale * g.scale);
  MoveWindow(g.edit, room + std::lround(r.left * g.scale), room + std::lround((r.top + r.bottom) / 2 * g.scale) - h / 2, std::lround((r.right - r.left) * g.scale), h, FALSE);
}

void ShowHots() {
  for (auto& h : g.hots)
    if (h.v) h.v.IsVisible(h.pages >> g.at & 1);
}

void Rebuild() {
  g.dirty = true;
  if (g.shown) Build(), Fit(), UnderCursor();
}

void Refresh(bool slide) {
  g.outdated = true;
  if (!g.shown || g.dirty) return;
  g.outdated = false;
  CloseMenu();
  Classic() ? FillClassic(slide) : FillBar(slide);
  UpdateResults();
  g.ring ? SetOver(g.over, true) : UnderCursor();
}

void TurnPage() {
  const Page to = Visible(), from = g.at;
  if (!g.root || to == from) return;
  g.at = to;
  SetOver({});
  ShowHots();
  auto const &in = g.pages[to], &out = g.pages[from];
  in.IsVisible(true);
  Animate(in, L"Offset", float3{0, to == Find ? gap::l : -gap::l, 0}, float3{0, 0, 0}, kEnter);
  Animate(in, L"Opacity", 0.f, 1.f, kFade);
  Play([&] { Animate(out, L"Opacity", std::nullopt, 0.f, kFade); }, [from] {
    if (g.pages[from]) g.pages[from].IsVisible(g.at == from);
  });
  if (Bar()) BarPage();
}

// ---- opening and closing

static bool SetMonitor(HMONITOR mon) {  // true when the menu must be drawn again for it
  UINT dpi = 96, dpiY;
  GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dpiY);
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(mon, &mi);
  g.mon = mon, g.work = mi.rcWork;
  const float scale = std::exchange(g.scale, dpi / 96.f);
  g.left = LiteRegDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", L"TaskbarAl", 1) == 0;
  return scale != g.scale || Size() != s_built;
}

// The display changed under the open menu: taking focus from an exclusive fullscreen game restores the desktop resolution
// after Show() has placed the window for the game's.
static void EndDrag(bool drop);
static void Reposition() {
  if (!g.shown || g.dirty) return;
  EndDrag(false);
  CloseMenu();
  if (SetMonitor(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTOPRIMARY))) Build();
  Fit();
}

// Takes the foreground, also from a fullscreen app. A zero mouse move makes this the process that sent the last input, which
// Windows lets take the foreground.
static bool TakeFocus() {
  if (!SetForegroundWindow(g.hwnd) || GetForegroundWindow() != g.hwnd) {
    INPUT none{INPUT_MOUSE};
    SendInput(1, &none, sizeof none);
    SetForegroundWindow(g.hwnd);
  }
  SetFocus(g.edit);
  return GetForegroundWindow() == g.hwnd;
}

// 250 ms after opening: focus changes in the first 200 ms are ignored by WM_ACTIVATE, so look at the result once.
static void CheckFocus() {
  const HWND fg = GetForegroundWindow();
  if (!g.shown || fg == g.hwnd) return;
  wchar_t cls[32]{};
  if (fg) GetClassNameW(fg, cls, 32);
  const bool taskbar = !fg || !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd");
  if (g.focused && !taskbar) return Hide();  // the user went elsewhere
  if (!TakeFocus()) LOG(L"focus: still on another window (class %s)", cls);
}

static bool GameOrFullscreenActive() {
  QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
  return SUCCEEDED(SHQueryUserNotificationState(&state)) &&
         (state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE);
}

void Show(HMONITOR mon) {  // the Start button's monitor
  KillTimer(g.hwnd, kTimerRelease), KillTimer(g.hwnd, kTimerLoad), KillTimer(g.hwnd, kTimerTrim), KillTimer(g.hwnd, kTimerTrimCheck);
  const bool reopening = std::exchange(g.closing, false);  // back from where the closing panel is
  if (reopening) Reset();
  POINT pt;
  GetCursorPos(&pt);
  const bool other = SetMonitor(mon ? mon : MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY));
  g.shown = true;
  if (other || g.dirty || !g.root) {
    Build();
  } else {
    if (g.outdated) Refresh();
    for (auto* l : g.lists) l->Scroll(0, false);
    UpdateField();
  }
  Fit();
  Enter(reopening);
  g.focused = TakeFocus();
  SetPropW(g.hwnd, L"LiteStart.Open", HANDLE(1));  // read by LiteHook
  SetTimer(g.hwnd, kTimerFocus, 250, nullptr);
  g.openTime = GetTickCount64();
  if (g.set.windows) Async(g.hwnd, WM_APP_WINDOWS, 0, [apps = g.apps, px = g.iconPx] { return ListWindows(apps, px); });
}

void Reset() {  // the menu opens with an empty search box and everything folded
  if (g.renaming >= 0) g.renaming = -1;
  if (!g.status.empty()) Say({});
  if (g.chip != ChipAll) SetChip(ChipAll);
  SetView(View::Root);
  g.results.clear(), g.results.shrink_to_fit();
  g.files.clear(), g.files.shrink_to_fit();
  g.recentFiles.clear(), g.recentFiles.shrink_to_fit();
  g.procs.clear(), g.procs.shrink_to_fit();
  g.windows.clear(), g.windows.shrink_to_fit();
  if (FoldClassic()) g.outdated = true;
}

static void Closed() {
  ShowWindow(g.hwnd, SW_HIDE);
  EndBoost();
  Reset();
  if (std::exchange(g.saveUsed, false)) SaveState(g.set);
  SetTimer(g.hwnd, kTimerTrim, kTrimAfter, nullptr);
  SetTimer(g.hwnd, kTimerLoad, 3000, nullptr);  // Windows has counted what was started by then
  SetTimer(g.hwnd, kTimerRelease, kKeepDrawn, nullptr);
}

// Closing never touches focus: an exclusive fullscreen game that lost it when the menu opened stays minimized until the user
// switches back. Forcing it back flipped the resolution and took 12 s to settle.
void Hide() {
  if (!g.shown) return;
  EndDrag(false);
  g.shown = false;
  g.openTime = 0;
  RemovePropW(g.hwnd, L"LiteStart.Open");
  if (GetCapture() == g.hwnd) ReleaseCapture();
  HideTooltip();
  CloseMenu();
  SetOver({});
  StopCaret();
  for (auto t : {kTimerFocus, kTimerStatus, kTimerBar, kTimerTip}) KillTimer(g.hwnd, t);
  g.closing = true;
  static unsigned count = 0;
  Leave([n = ++count] {
    if (g.closing && n == count) g.closing = false, Closed();
  });
}

static void TrimNow() {
  if (g.shown || g.closing) return;
  GfxTrim();
  CompactHeaps();
  TrimWorkingSet(g.root ? kWarmFloor : kColdFloor);
  SetTimer(g.hwnd, kTimerTrimCheck, 3000, nullptr);  // one follow-up after DComp finishes committing
}

static void Release() {
  if (g.shown || g.closing) return;
  Drop();
  DropMenu();
  DropTooltip();
  GfxRelease();
  CompactHeaps();
  TrimWorkingSet(kColdFloor);
}

// From LiteHook.dll. wParam bit 1: the menu was open when the Start button was pressed. That press took focus and closed
// it, so the click must not open it again.
static void Toggle(HMONITOR mon, WPARAM how) {
  const bool open = g.shown;
  if (open || (how & 2)) Hide();
  else Show(mon);
}

// ---- when something fails

void LogError(wchar_t const* where) {
  try {
    throw;
  } catch (winrt::hresult_error const& e) {
    LOG(L"error in %s: 0x%08X %s", where, unsigned(e.code()), e.message().c_str());
  } catch (std::exception const& e) {
    LOG(L"error in %s: %hs", where, e.what());
  } catch (...) {
    LOG(L"error in %s", where);
  }
}

// In a catch block. A lost graphics device ends up here too: everything drawn is dropped and built once more. When that fails, or
// the next error comes at once, the menu closes; the next opening tries again. The compositor stays: Windows ends a process that lets
// go of one while it still owes the answer to RequestCommitAsync.
static void Recover(wchar_t const* where) {
  static ULONGLONG last = 0;
  LogError(where);
  const bool again = GetTickCount64() - last < 2000 && last, open = g.shown;
  last = GetTickCount64();
  g.dirty = true;
  try {
    Drop();
    GfxRelease();
    if (open && !again) return Show(g.mon);
  } catch (...) {
    LogError(L"building again");
    try {
      Drop();
    } catch (...) {
      LogError(L"dropping what was built");
    }
  }
  if (!open) return;
  g.shown = g.closing = false;
  RemovePropW(g.hwnd, L"LiteStart.Open");
  Closed();
}

// ---- commands from Lited

static void Reload() {
  ReloadSettings(g.set);
  SetSearchOptions(g.set);
  LoadLook();
  StartLoad();  // the other layout shows other lists
  Rebuild();
}

static void ResetUsed() {
  FILETIME now;
  GetSystemTimeAsFileTime(&now);
  g.set.since = uint64_t(now.dwHighDateTime) << 32 | now.dwLowDateTime;
  g.set.used.clear();
  g.saveUsed = false;
  SaveState(g.set);
  StartLoad();
  Refresh();
}

// ---- keys

static void DeleteWordLeft() {  // Ctrl+Backspace; the plain edit control would type a box character
  DWORD a = 0, b = 0;
  SendMessageW(g.edit, EM_GETSEL, WPARAM(&a), LPARAM(&b));
  if (a == b) {
    std::wstring_view q = g.renaming >= 0 ? g.rename : g.query;
    while (a > 0 && q[a - 1] == L' ') --a;
    while (a > 0 && q[a - 1] != L' ') --a;
  }
  SendMessageW(g.edit, EM_SETSEL, a, b);
  SendMessageW(g.edit, EM_REPLACESEL, TRUE, LPARAM(L""));
}

// Keys reach the edit control, which keeps focus while the menu is open. Returns true when handled.
static bool OnKey(UINT vk) {
  const bool shift = GetKeyState(VK_SHIFT) < 0, ctrl = GetKeyState(VK_CONTROL) < 0;
  if (MenuOpen()) {
    if (vk == 'K' && ctrl) return CloseMenu(), true;
    return MenuKey(vk);
  }
  const bool search = Visible() == Find && g.renaming < 0;
  switch (vk) {
    case VK_ESCAPE:
      if (g.dragging) EndDrag(false);
      else if (ConfirmOpen()) CloseConfirm();
      else if (CloseLetterGrid()) {}
      else if (CloseAllApps()) {}
      else if (g.renaming >= 0) EndRename(false);
      else if (!g.query.empty()) SetWindowTextW(g.edit, L"");
      else if (g.view != View::Root) SetView(View::Root);
      else if (Bar() && BarHomeKey(VK_ESCAPE)) {}
      else Hide();
      return true;
    case VK_RETURN:
      if (g.renaming >= 0) EndRename(true);
      else if (g.ring) Activate();
      else if (search) SearchKey(vk, ctrl, shift);
      return true;
    case VK_TAB:
      if (!ctrl) NextGroup(shift ? -1 : 1);
      else if (search && g.view == View::Root) SetChip(g.chip + (shift ? -1 : 1));
      return true;
    case VK_UP: case VK_DOWN:
      if (Bar() && !search && BarHomeKey(vk)) return true;
      if (!search || g.ring) return Navigate(0, vk == VK_DOWN ? 1.f : -1.f), true;
      return SearchKey(vk, ctrl, shift);
    case VK_PRIOR: case VK_NEXT: case VK_HOME: case VK_END:
      if (Bar() && !search && BarHomeKey(vk)) return true;
      if (search && !g.ring) return SearchKey(vk, ctrl, shift);
      if (g.over.list) {
        List* l = g.over.list;
        int to = g.over.i;
        if (vk == VK_HOME) to = l->Next(-1, 1);
        else if (vk == VK_END) to = l->Next(int(l->rows.size()), -1);
        else {
          const int dir = vk == VK_NEXT ? 1 : -1;
          for (int s = std::max(1, int(l->ViewH() / RowH()) - 1); s > 0; --s) to = l->Next(to, dir);
        }
        if (to >= 0) l->Show(to), SetOver({l, to}, true);
        return true;
      }
      return false;
    case VK_LEFT: case VK_RIGHT:
      if (Bar() && !search && BarHomeKey(vk)) return true;
      if (search && SearchKey(vk, ctrl, shift)) return true;
      if (!g.ring) return false;
      return Navigate(vk == VK_RIGHT ? 1.f : -1.f, 0), true;
    case VK_F10:
      if (!shift) return false;
      [[fallthrough]];
    case VK_APPS:
      search && !g.ring ? SelectedMenu() : Context(true);
      return true;
    case 'A':
      if (ctrl) SendMessageW(g.edit, EM_SETSEL, 0, -1);
      return ctrl;
    case VK_BACK:
      if (ctrl) return DeleteWordLeft(), true;
      if (!g.query.empty() || g.view == View::Root || g.renaming >= 0) return false;
      return SetView(View::Root), true;
  }
  if (!search || !ctrl || !SearchKey(vk, ctrl, shift)) return false;
  return true;
}

LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_NCHITTEST) return HTTRANSPARENT;  // the menu handles the mouse; it draws the text where the edit is not
  try {
    const bool key = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
    if (key && wp == VK_RETURN && lp & 1 << 30) return 0;  // held down: it must not answer a question it just asked
    if (msg == WM_CHAR && MenuOpen()) return MenuChar(wchar_t(wp)), 0;
    if (key && OnKey(UINT(wp))) return g.shown ? UpdateField() : void(), 0;
    if (msg == WM_CHAR && wcschr(L"\r\n\x1b\t\x01\x0b\x7f", wchar_t(wp))) return 0;
    if (msg == WM_CHAR && g.ring && wp >= 32) SetOver({});  // typing while a list has focus returns focus to search
    const LRESULT r = CallWindowProcW(g.editProc, hwnd, msg, wp, lp);
    if ((key || msg == WM_CHAR) && g.shown) UpdateField();
    return r;
  } catch (...) {
    Recover(L"the search box");
    return 0;
  }
}

// ---- mouse

static void Drag(Drag what, float x, float y) {
  Element const* e = Get(g.held);
  if (!e || !e->drag) return;
  auto drag = e->drag;  // dropping fills the list again
  drag(what, x, y);
}

static void EndDrag(bool drop) {
  if (std::exchange(g.dragging, false)) Drag(drop ? Drag::Drop : Drag::Cancel, g.press.x, g.press.y);
  if (!drop) g.pressed = g.selecting = false, PressOver(false), DropBar();
}

static void SelectTo(float x) {
  SendMessageW(g.edit, EM_SETSEL, g.selAnchor, FieldChar(x));
  UpdateField();
}

static void MouseMove(float x, float y) {
  if (g.selecting) return SelectTo(x);
  if (DragBar(y)) return;
  if (g.pressed && !g.dragging && std::hypot(x - g.press.x, y - g.press.y) > 5) {
    Element const* e = Get(g.held);
    g.dragging = e && e->drag;
  }
  if (g.dragging) return g.press = {x, y}, Drag(Drag::Move, x, y);
  if (g.pressed) return SetOver(Under(x, y) == g.held ? g.held : Focus{});
  TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, g.hwnd};
  TrackMouseEvent(&t);
  OnMouse(x, y);
}

static bool OnText(float x, float y) { return !MenuOpen() && In(FieldText(), x, y); }

static void MouseDown(float x, float y) {
  HideTooltip();
  SetFocus(g.edit);
  if (MenuOpen()) return CloseMenu();
  if (!In({0, 0, W, H}, x, y)) return Hide();  // in the shadow
  OnMouse(x, y);
  SetCapture(g.hwnd);
  if (GrabBar(x, y)) return;
  if (OnText(x, y)) {
    DWORD a = 0, b = 0;
    SendMessageW(g.edit, EM_GETSEL, WPARAM(&a), LPARAM(&b));
    if (GetKeyState(VK_SHIFT) >= 0) g.selAnchor = FieldChar(x);
    else if (g.selAnchor != a && g.selAnchor != b) g.selAnchor = a;
    g.selecting = true;
    return SelectTo(x);
  }
  g.pressed = true;
  g.press = {x, y};
  g.held = g.over;
  PressOver(true);
}

static void MouseUp(float x, float y) {
  const bool pressed = std::exchange(g.pressed, false), dragged = g.dragging;
  g.selecting = false;
  PressOver(false);
  DropBar();
  if (dragged) EndDrag(true);  // while the mouse is still captured: losing it cancels a drag
  if (GetCapture() == g.hwnd) ReleaseCapture();
  if (dragged) return UnderCursor();
  if (pressed && g.held && Under(x, y) == g.held) SetOver(g.held), Activate();
  else OnMouse(x, y);
}

// ---- messages

static LRESULT Handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  static const UINT toggleMsg = RegisterWindowMessageW(L"LiteStart.Toggle"), taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated"),
                    commandMsg = RegisterWindowMessageW(LITESTART_COMMAND_MESSAGE);
  if (msg == toggleMsg) {
    // A click names its taskbar. The Win key always names the main one, so it opens on the cursor's monitor, like Windows.
    return Toggle((wp & 1) ? nullptr : MonitorFromWindow(HWND(lp), MONITOR_DEFAULTTOPRIMARY), wp), 1;
  }
  if (msg == commandMsg) {
    if (wp == LITESTART_CMD_OFF) SetEnabled(false);
    else if (wp == LITESTART_CMD_RELOAD) Reload();
    else if (wp == LITESTART_CMD_RESET_USED) ResetUsed();
    return 1;
  }
  if (msg == taskbarCreated) {  // explorer restarted: its copy of the DLL is gone
    LOG(L"explorer restarted");
    WatchApps();
    DropInjection();  // explorer may have died before the DLL answered
    if (g.set.enabled) Hook();
    return 0;
  }
  if ((msg == WM_SETTINGCHANGE || LiteLookChanged(msg, wp, lp)) && LoadLook()) Rebuild();  // the text size has no notice of its own
  const float x = (GET_X_LPARAM(lp) - Room()) / g.scale, y = (GET_Y_LPARAM(lp) - Room()) / g.scale;  // panel DIPs
  switch (msg) {
    case WM_TIMER:
      switch (wp) {
        case kTimerLoad:
          KillTimer(hwnd, wp);
          if (!g.shown && !g.closing && !GameOrFullscreenActive() && ListsOutdated()) StartLoad();
          return 0;
        case kTimerRelease: return KillTimer(hwnd, wp), Release(), 0;
        case kTimerTrim: return KillTimer(hwnd, wp), TrimNow(), 0;
        case kTimerTrimCheck:
          KillTimer(hwnd, wp);
          if (!g.shown && !g.closing && PrivateMemory() > (g.root ? kWarmFloor : kColdFloor) + (1 << 20)) TrimWorkingSet(g.root ? kWarmFloor : kColdFloor);
          return 0;
        case kTimerFocus: return KillTimer(hwnd, wp), CheckFocus(), 0;
        case kTimerStatus: return KillTimer(hwnd, wp), Say({}), 0;
        case kTimerCaret: return BlinkCaret(), 0;
        case kTimerBoost: return EndBoost(), 0;
        case kTimerBar: return BarTimer(), 0;
        case kTimerTip: return TooltipTimer(), 0;
      }
      return 0;
    case WM_ACTIVATE:
      if (LOWORD(wp) != WA_INACTIVE) g.focused = true;
      // Not in the first 200 ms: the mouse button going up on the Start button can move focus after Show() ran.
      else if (GetTickCount64() - g.openTime > 200) Hide();
      return 0;
    case WM_SYSCOMMAND:
      if ((wp & 0xfff0) == SC_CLOSE) return Hide(), 0;  // Alt+F4 closes the menu; without this LiteStart exits
      if ((wp & 0xfff0) == SC_KEYMENU) return 0;        // Alt or F10 alone would swallow the next key
      break;
    case WM_SETCURSOR:
      if (LOWORD(lp) == HTCLIENT) {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(hwnd, &p);
        SetCursor(LoadCursorW(nullptr, OnText((p.x - Room()) / g.scale, (p.y - Room()) / g.scale) ? IDC_IBEAM : IDC_ARROW));
        return TRUE;
      }
      break;
    case WM_MOUSEMOVE: {
      const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      if (p.x == g.mouse.x && p.y == g.mouse.y) return 0;  // Windows also sends this when nothing moved
      g.mouse = p;
      if (g.shown) MouseMove(x, y);
      return 0;
    }
    case WM_LBUTTONDOWN:
      if (g.shown) MouseDown(x, y);
      return 0;
    case WM_LBUTTONDBLCLK:
      if (!g.shown) return 0;
      if (OnText(x, y)) SendMessageW(g.edit, EM_SETSEL, 0, -1), UpdateField();
      else MouseDown(x, y);
      return 0;
    case WM_LBUTTONUP:
      if (g.shown) MouseUp(x, y);
      return 0;
    case WM_CAPTURECHANGED:
      if (HWND(lp) != hwnd && (g.pressed || g.dragging || g.selecting)) EndDrag(false);  // another window took the mouse
      return 0;
    case WM_RBUTTONUP:
      if (!g.shown) return 0;
      HideTooltip();
      if (MenuOpen()) CloseMenu();
      if (!In({0, 0, W, H}, x, y)) return Hide(), 0;
      OnMouse(x, y);
      g.anchor = {x, y, x, y};
      Context(false);
      return 0;
    case WM_MOUSELEAVE:
      if (!g.pressed && !g.selecting && !g.ring) OnMouse(-1, -1);
      return 0;
    case WM_MOUSEWHEEL:
      if (g.shown) Wheel(GET_WHEEL_DELTA_WPARAM(wp) / 120.f);
      return 0;
    case WM_KEYDOWN:
      if (OnKey(UINT(wp)) && g.shown) UpdateField();
      return 0;
    case WM_COMMAND:
      if (HWND(lp) == g.edit && HIWORD(wp) == EN_CHANGE) OnQuery();
      return 0;
    case WM_APP_CALL:
      return (*std::unique_ptr<std::function<void()>>(reinterpret_cast<std::function<void()>*>(lp)))(), 0;
    case WM_APP_FILES: {
      std::unique_ptr<std::vector<Result>> files(reinterpret_cast<std::vector<Result>*>(lp));
      if (wp != g.gen) return 0;
      g.filesPending = false;
      if (std::ranges::equal(g.files, *files, {}, &Result::target, &Result::target)) return UpdateResults(), 0;
      g.files = std::move(*files);
      UpdateResults();
      return 0;
    }
    case WM_APP_PREVIEW:
      return ShowPreview(std::unique_ptr<FilePreview>(reinterpret_cast<FilePreview*>(lp)), unsigned(wp)), 0;
    case WM_APP_DONE:
      return TakeDone(std::unique_ptr<Done>(reinterpret_cast<Done*>(lp))), 0;
    case WM_APP_WINDOWS: {
      std::unique_ptr<std::vector<OpenWindow>> windows(reinterpret_cast<std::vector<OpenWindow>*>(lp));
      if (g.shown) g.windows = std::move(*windows), UpdateResults();
      return 0;
    }
    case WM_APP_LOADED:
      return TakeLoaded(std::unique_ptr<Loaded>(reinterpret_cast<Loaded*>(lp))), 0;
    case WM_APP_APPS:
      if (const HANDLE lock = SHChangeNotification_Lock(HANDLE(wp), DWORD(lp), nullptr, nullptr)) SHChangeNotification_Unlock(lock);  // frees the notice
      // Installers cause several: one load 3 s after the first. While open, closing the menu starts it.
      if (!std::exchange(g.stale, true) && !g.shown && !g.closing) SetTimer(hwnd, kTimerLoad, 3000, nullptr);
      return 0;
    case WM_GETOBJECT:
      if (LONG(lp) == OBJID_CLIENT) return AccessObject(wp);
      break;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
      return Reposition(), 0;  // while closed, nothing: Show() sizes the window for its monitor
    case WM_SETTINGCHANGE:
      if (lp && !wcscmp(LPCWSTR(lp), L"Environment")) Background(LoadCommands);  // PATH may have changed
      if (wp == SPI_SETWORKAREA) Reposition();  // the taskbar moves after WM_DISPLAYCHANGE
      return 0;
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_ENDSESSION:
      if (wp) SaveState(g.set, true);
      return 0;
    case WM_DESTROY:
      SaveState(g.set, true);
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  try {
    return Handle(hwnd, msg, wp, lp);
  } catch (...) {
    Recover(std::format(L"message {:#x}", msg).c_str());
    return 0;
  }
}
