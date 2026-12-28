// Menus in their own top-level popup window: can extend past Classic and 152 px Bar, never steal focus,
// use Windows 11 rounded corners + shadow + acrylic, and support full mouse and keyboard navigation.
#include "ui.h"
#include <dwmapi.h>
#include <windowsx.h>
#include <windows.ui.composition.interop.h>

namespace {
struct PopupState {
  HWND hwnd{};
  wuc::Desktop::DesktopWindowTarget target{nullptr};
  wuc::ContainerVisual root{nullptr}, content{nullptr};
  Hover hover;
  std::vector<MenuItem> items;
  std::vector<D2D1_RECT_F> rects;
  int sel = -1;
  float w = 0, h = 0;
  bool open = false;
  bool fromKeyboard = false;
  Focus returnFocus;
} m;

void SelectItem(int idx) {
  if (idx == m.sel) return;
  m.sel = idx;
  if (idx >= 0 && size_t(idx) < m.rects.size() && !m.items[idx].disabled) m.hover.Show(m.rects[idx], kRadius);
  else m.hover.Hide();
}

int NextEnabled(int from, int dir) {
  const int n = int(m.items.size());
  if (n == 0) return -1;
  for (int step = 0; step < n; ++step) {
    const int i = (from + dir * (step + 1) + n * 2) % n;
    if (!m.items[i].disabled) return i;
  }
  return -1;
}

void RunItem(int idx) {
  if (idx < 0 || size_t(idx) >= m.items.size() || m.items[idx].disabled) return;
  auto act = m.items[idx].act;
  CloseMenu();
  if (act) act();
}

LRESULT CALLBACK PopupProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
      TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, hwnd};
      TrackMouseEvent(&t);
      const float x = GET_X_LPARAM(lp) / g.scale, y = GET_Y_LPARAM(lp) / g.scale;
      int hit = -1;
      for (size_t i = 0; i < m.rects.size(); ++i)
        if (!m.items[i].disabled && In(m.rects[i], x, y)) {
          hit = int(i);
          break;
        }
      SelectItem(hit);
      return 0;
    }
    case WM_MOUSELEAVE:
      SelectItem(-1);
      return 0;
    case WM_LBUTTONDOWN:
      if (m.sel >= 0) m.hover.Press(true);
      return 0;
    case WM_LBUTTONUP: {
      m.hover.Press(false);
      const float x = GET_X_LPARAM(lp) / g.scale, y = GET_Y_LPARAM(lp) / g.scale;
      for (size_t i = 0; i < m.rects.size(); ++i)
        if (!m.items[i].disabled && In(m.rects[i], x, y)) {
          RunItem(int(i));
          break;
        }
      return 0;
    }
    case WM_RBUTTONUP:
      CloseMenu();
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

void EnsurePopupWindow() {
  if (m.hwnd) return;
  WNDCLASSW wc{};
  wc.lpfnWndProc = PopupProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = L"LiteStart.PopupMenu";
  RegisterClassW(&wc);
  m.hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                           wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, g.hwnd, nullptr, wc.hInstance, nullptr);
  if (!m.hwnd) return;
  BOOL on = TRUE;
  DwmSetWindowAttribute(m.hwnd, 17 /* DWMWA_USE_HOSTBACKDROPBRUSH */, &on, sizeof on);
  DWM_WINDOW_CORNER_PREFERENCE round = DWMWCP_ROUND;
  DwmSetWindowAttribute(m.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &round, sizeof round);
  namespace desktop = ABI::Windows::UI::Composition::Desktop;
  winrt::check_hresult(g.comp.as<desktop::ICompositorDesktopInterop>()->CreateDesktopWindowTarget(
      m.hwnd, TRUE, reinterpret_cast<desktop::IDesktopWindowTarget**>(winrt::put_abi(m.target))));
}
}  // namespace

std::wstring KeyText(Key k) {
  if (!k.vk) return {};
  std::wstring out = k.ctrl ? L"Ctrl+" : L"";
  if (k.shift) out += L"Shift+";
  if (k.vk == VK_RETURN) return out + L"Enter";
  if (k.vk == VK_DELETE) return out + L"Del";
  if (k.vk == VK_ESCAPE) return out + L"Esc";
  return out + wchar_t(k.vk);
}

bool MenuOpen() { return m.open; }

void CloseMenu() {
  if (!m.open) return;
  m.open = false;
  const bool restore = m.fromKeyboard || g.ring;
  const Focus back = m.returnFocus;
  m.items.clear(), m.rects.clear(), m.sel = -1;
  m.hover = {}, m.root = nullptr, m.content = nullptr;
  if (m.target) m.target.Root(nullptr);
  if (m.hwnd) ShowWindow(m.hwnd, SW_HIDE);
  if (restore && Get(back)) SetOver(back, true);
}

void DropMenu() {
  CloseMenu();
  m.target = nullptr;
  if (m.hwnd) DestroyWindow(m.hwnd), m.hwnd = nullptr;
}

bool MenuKey(UINT vk) {
  if (!m.open) return false;
  switch (vk) {
    case VK_ESCAPE:
    case VK_APPS:
      CloseMenu();
      return true;
    case VK_RETURN:
      if (m.sel >= 0) RunItem(m.sel);
      else CloseMenu();
      return true;
    case VK_DOWN:
    case VK_TAB:
      SelectItem(NextEnabled(m.sel, 1));
      return true;
    case VK_UP:
      SelectItem(NextEnabled(m.sel < 0 ? 0 : m.sel, -1));
      return true;
    case VK_HOME:
      SelectItem(NextEnabled(-1, 1));
      return true;
    case VK_END:
      SelectItem(NextEnabled(0, -1));
      return true;
    case VK_LEFT:
    case VK_RIGHT:
      return true;
  }
  return false;
}

bool MenuChar(wchar_t ch) {
  if (!m.open || ch < 32) return false;
  const wchar_t want = towlower(ch);
  const int n = int(m.items.size());
  for (int step = 1; step <= n; ++step) {
    const int i = (m.sel + step + n) % n;
    if (!m.items[i].disabled && !m.items[i].label.empty() && towlower(m.items[i].label[0]) == want) {
      SelectItem(i);
      return true;
    }
  }
  return true;
}

void OpenMenu(std::vector<MenuItem> items, bool keyboard) {
  HideTooltip();
  const Focus from = m.open ? m.returnFocus : g.ring ? g.over : Focus{};
  keyboard |= g.ring;
  CloseMenu();
  if (items.empty() || !g.comp || !g.hwnd) return;
  EnsurePopupWindow();
  if (!m.hwnd || !m.target) return;

  const float rowH = std::round(32 * textScale), edge = gap::xs, lineH = 2 * gap::xs + 1;
  float textW = 0, keysW = 0, h = 2 * edge;
  for (auto const& it : items) {
    textW = std::max(textW, TextWidth(it.label, Type::Body));
    if (it.key.vk) keysW = std::max(keysW, TextWidth(KeyText(it.key), Type::Caption) + gap::xl);
    h += rowH + (it.line ? lineH : 0);
  }
  const float w = std::clamp(std::ceil(edge + gap::m + 16 + gap::m + textW + keysW + gap::m + edge), 160.f, 340.f);

  // Convert g.anchor (panel DIPs) to screen pixels and keep the menu inside g.work
  RECT win{};
  GetWindowRect(g.hwnd, &win);
  const int room = Room();
  const int ax1 = win.left + room + std::lround(g.anchor.left * g.scale);
  const int ay1 = win.top + room + std::lround(g.anchor.top * g.scale);
  const int ax2 = win.left + room + std::lround(g.anchor.right * g.scale);
  const int ay2 = win.top + room + std::lround(g.anchor.bottom * g.scale);
  const int pw = std::lround(w * g.scale), ph = std::lround(h * g.scale), pad = std::lround(gap::xs * g.scale);
  const RECT& wa = g.work;
  int sx = ax1 + pw <= wa.right - pad ? ax1 : std::max<int>(wa.left + pad, ax2 - pw);
  const bool fitsBelow = ay2 + pad + ph <= wa.bottom - pad;
  const bool fitsAbove = ay1 - pad - ph >= wa.top + pad;
  int sy = fitsBelow ? ay2 + pad : fitsAbove ? ay1 - pad - ph : std::clamp<int>(ay2 + pad, wa.top + pad, std::max<int>(wa.top + pad, wa.bottom - pad - ph));
  const bool flipped = !fitsBelow && fitsAbove;

  BOOL dark = !look.light;
  DwmSetWindowAttribute(m.hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
  COLORREF border = RGB((look.c.flyoutStroke >> 16) & 255, (look.c.flyoutStroke >> 8) & 255, look.c.flyoutStroke & 255);
  DwmSetWindowAttribute(m.hwnd, DWMWA_BORDER_COLOR, &border, sizeof border);

  m.w = w, m.h = h;
  m.items = std::move(items);
  m.rects.clear();
  m.sel = -1;
  m.open = true;
  m.fromKeyboard = keyboard;
  m.returnFocus = from;

  m.root = g.comp.CreateContainerVisual();
  m.root.Scale({g.scale, g.scale, 1});
  m.root.Size({w, h});
  m.content = g.comp.CreateContainerVisual();
  m.content.Size({w, h});
  m.root.Children().InsertAtTop(m.content);

  // Native Acrylic surface (solid in high contrast or transparency off)
  auto bg = g.comp.CreateSpriteVisual();
  bg.Size({w, h});
  const unsigned flyoutBase = Lite() && !look.light && !look.oled ? 0x121214u : look.c.flyout.solid;
  if (look.transparency && !look.highContrast) {
    bg.Brush(g.comp.CreateHostBackdropBrush());
    m.content.Children().InsertAtTop(bg);
    const unsigned tint = Fade(0xFF000000 | flyoutBase, look.c.flyout.luminosity);
    Place(m.content, Paint(w, h, [w, h, tint](DC* dc) { Fill(dc, {0, 0, w, h}, 0, tint); }), 0, 0);
  } else {
    bg.Brush(g.comp.CreateColorBrush(WinColor(0xFF000000 | flyoutBase)));
    m.content.Children().InsertAtTop(bg);
  }

  m.hover.Build(m.content);
  std::vector<float> tops;
  float top = edge;
  for (auto const& it : m.items) {
    if (it.line) top += lineH;
    tops.push_back(top);
    m.rects.push_back({edge, top, w - edge, top + rowH - 2});
    top += rowH;
  }

  Place(m.content, Paint(w, h, [&](DC* dc) {
          for (size_t i = 0; i < m.items.size(); ++i) {
            MenuItem const& it = m.items[i];
            const float t = tops[i], b = t + rowH - 2, left = edge + gap::m;
            const unsigned color = it.disabled ? look.c.text3 : it.danger ? look.c.critical : look.c.text;
            if (it.line) Fill(dc, {edge, t - gap::xs - 1, w - edge, t - gap::xs}, 0, look.c.divider);
            if (it.icon) Image(dc, it.icon.get(), {left, (t + b) / 2 - 8, left + 16, (t + b) / 2 + 8});
            else if (it.glyph) Glyph(dc, it.glyph, 16, {left, t, left + 16, b}, color);
            Text(dc, it.label, Type::Body, {left + 16 + gap::m, t, w - edge - gap::m, b}, color);
            if (it.key.vk) Text(dc, KeyText(it.key), Type::Caption, {left, t, w - edge - gap::m, b}, look.c.text2, Align::Right);
          }
        }), 0, 0);

  m.target.Root(m.root);
  SetWindowPos(m.hwnd, HWND_TOPMOST, sx, sy, pw, ph, SWP_SHOWWINDOW | SWP_NOACTIVATE);
  Animate(m.content, L"Opacity", 0.f, 1.f, kFade);
  Animate(m.content, L"Offset", float3{0, flipped ? gap::s : -gap::s, 0}, float3{0, 0, 0}, kEnter);
  if (keyboard) SelectItem(NextEnabled(-1, 1));
}

void AppMenu(std::wstring const& name, std::wstring const& target) {
  auto open = [&](Act act) { return [name, target, act] { Open(name, target, act); }; };
  std::vector<MenuItem> items{{L"\xE8A7", {}, L"Open", open(Act::Open)}};
  if (!IsPackaged(target)) items.push_back({L"\xEA18", {}, L"Run as administrator", open(Act::Admin)});
  items.push_back({L"\xE838", {}, L"Open file location", open(Act::Location)});
  auto change = [](auto edit) { return [edit] { edit(g.set.pins), PinsChanged(); }; };
  auto& pins = g.set.pins;
  const size_t at = std::ranges::find_if(pins, [&](Pin const& p) { return p.folder.empty() && p.apps.front() == target; }) - pins.begin();
  if (Pinned(target)) items.push_back({L"\xE77A", {}, L"Unpin from Start", change([target](auto& p) { Unpin(p, target); }), nullptr, {}, true});
  else if (AppIndex(target) >= 0)
    items.push_back({L"\xE718", {}, L"Pin to Start", change([target](auto& p) { p.push_back({L"", {target}}); }), nullptr, {}, true});
  bool moveSep = true;
  if (at < pins.size() && at > 0) {
    items.push_back({L"\xE74A", {}, L"Move to top", change([at](auto& p) { MovePin(p, at, 0); }), nullptr, {}, std::exchange(moveSep, false)});
    items.push_back({L"\xE70E", {}, L"Move up", change([at](auto& p) { MovePin(p, at, at - 1); }), nullptr, {}, std::exchange(moveSep, false)});
  }
  if (at + 1 < pins.size())
    items.push_back({L"\xE70D", {}, L"Move down", change([at](auto& p) { MovePin(p, at, at + 2); }), nullptr, {}, std::exchange(moveSep, false)});
  items.push_back({L"\xE74D", {}, IsPackaged(target) ? L"App settings" : L"Uninstall", open(Act::Uninstall), nullptr, {}, true});
  OpenMenu(std::move(items));
}

void AccountMenu() {
  auto power = [](wchar_t const* glyph, wchar_t const* label, Power p, bool line = false) {
    return MenuItem{glyph, {}, label, [p, label] { Do({Kind::Power, label, {}, std::to_wstring(int(p))}); }, nullptr, {}, line};
  };
  OpenMenu({
      {L"\xE77B", {}, L"Change account settings", [] { Open(L"Account settings", L"ms-settings:yourinfo"); }},
      power(L"\xE72E", L"Lock", Power::Lock, true),
      power(L"\xF3B1", L"Sign out", Power::SignOut),
  });
}

void PowerMenu() {
  auto item = [](wchar_t const* glyph, wchar_t const* label, Power p, bool line = false) {
    return MenuItem{glyph, {}, label, [p, label] { Do({Kind::Power, label, {}, std::to_wstring(int(p))}); }, nullptr, {}, line};
  };
  std::vector<MenuItem> items{
      item(L"\xE72E", L"Lock", Power::Lock),
      item(L"\xF3B1", L"Sign out", Power::SignOut),
  };
  if (!PowerRestricted()) {
    items.push_back(item(L"\xE708", L"Sleep", Power::Sleep, true));
    if (CanHibernate()) items.push_back(item(L"\xE823", L"Hibernate", Power::Hibernate));
    items.push_back(item(L"\xE777", L"Restart", Power::Restart, true));
    items.push_back(item(L"\xE7E8", L"Shut down", Power::ShutDown));
  }
  OpenMenu(std::move(items));
}

void BarMoreMenu() {
  auto item = [](wchar_t const* glyph, wchar_t const* label, Power p, bool line = false) {
    return MenuItem{glyph, {}, label, [p, label] { Do({Kind::Power, label, {}, std::to_wstring(int(p))}); }, nullptr, {}, line};
  };
  std::vector<MenuItem> items{{L"\xE713", {}, L"Settings", [] { OpenHub(); }}};
  items.push_back(item(L"\xE72E", L"Lock", Power::Lock, true));
  if (!PowerRestricted()) {
    items.push_back(item(L"\xE708", L"Sleep", Power::Sleep));
    if (CanHibernate()) items.push_back(item(L"\xE823", L"Hibernate", Power::Hibernate));
    items.push_back(item(L"\xE7E8", L"Shut down", Power::ShutDown, true));
    items.push_back(item(L"\xE777", L"Restart", Power::Restart));
  }
  OpenMenu(std::move(items));
}
