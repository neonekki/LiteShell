// Menus: right-click menus and the power menu.
#include "ui.h"

std::wstring KeyText(Key k) {
  if (!k.vk) return {};
  std::wstring out = k.ctrl ? L"Ctrl+" : L"";
  if (k.shift) out += L"Shift+";
  if (k.vk == VK_RETURN) return out + L"Enter";
  if (k.vk == VK_DELETE) return out + L"Del";
  if (k.vk == VK_ESCAPE) return out + L"Esc";
  return out + wchar_t(k.vk);
}

void CloseMenu() {
  if (!g.menu.v) return;
  const bool keyboard = g.ring;
  SetOver({});
  auto old = std::exchange(g.menu, {});
  g.hots.resize(old.first);
  if (keyboard && Get(old.from)) SetOver(old.from, true);
  Play([&] { Animate(old.v, L"Opacity", std::nullopt, 0.f, kFade); }, [v = old.v] { Remove(v); });
}

// Opens below g.anchor, or above it when there is no room, inside the panel.
void OpenMenu(std::vector<MenuItem> items, bool keyboard) {
  const Focus from = g.menu.v ? g.menu.from : g.ring ? g.over : Focus{};
  keyboard |= g.ring;
  CloseMenu();
  SetOver({});
  if (items.empty() || !g.panel) return;
  const float rowH = std::round(32 * textScale), edge = gap::xs, lineH = 2 * gap::xs + 1;
  float text = 0, keys = 0, h = 2 * edge;
  for (auto& it : items) {
    text = std::max(text, TextWidth(it.label, Type::Body));
    if (it.key.vk) keys = std::max(keys, TextWidth(KeyText(it.key), Type::Caption) + gap::xl);
    h += rowH + (it.line ? lineH : 0);
  }
  const float w = std::clamp(std::ceil(edge + gap::m + 16 + gap::m + text + keys + gap::m + edge), 140.f, W - 2 * edge);
  const auto a = g.anchor;
  const float x = std::clamp(a.left + w > W - edge ? a.right - w : a.left, edge, std::max(edge, W - edge - w));
  const float below = a.bottom > a.top ? a.bottom + edge : a.bottom, above = (a.bottom > a.top ? a.top - edge : a.top) - h;
  const float y = std::clamp(below + h > H - edge && above >= edge ? above : below, edge, std::max(edge, H - edge - h));

  g.menu.v = g.comp.CreateContainerVisual();
  g.menu.first = g.hots.size();
  g.menu.from = from;
  const auto face = Paint(w, h, [&](DC* dc) {
    Fill(dc, {0, 0, w, h}, kPanelRadius, 0xFF000000 | look.c.flyout.solid);
    Outline(dc, {0, 0, w, h}, kPanelRadius, look.c.flyoutStroke);
  });
  auto shadow = g.comp.CreateDropShadow();
  shadow.Mask(face.Brush());
  shadow.BlurRadius(16);
  shadow.Offset({0, 8, 0});
  shadow.Color(WinColor(look.light ? 0x24000000 : 0x42000000));
  face.Shadow(shadow);
  Place(g.menu.v, face, x, y);
  g.menu.hover.Build(g.menu.v);
  std::vector<float> tops;
  float top = edge;
  for (auto& it : items) {
    if (it.line) top += lineH;
    tops.push_back(top);
    Hot& hot = AddHot({x + edge, y + top, x + w - edge, y + top + rowH - 2}, it.label, kEvery, 0, [act = it.act] {
      CloseMenu();
      if (act) act();
    });
    hot.menu = it.menu;
    hot.role = ROLE_SYSTEM_MENUITEM;
    top += rowH;
  }
  Place(g.menu.v, Paint(w, h, [&](DC* dc) {
          for (size_t i = 0; i < items.size(); ++i) {
            MenuItem const& it = items[i];
            const float t = tops[i], b = t + rowH - 2, left = edge + gap::m;
            const unsigned color = it.danger ? look.c.critical : look.c.text;
            if (it.line) Fill(dc, {0, t - gap::xs - 1, w, t - gap::xs}, 0, look.c.divider);
            if (it.icon) Image(dc, it.icon.get(), {left, (t + b) / 2 - 8, left + 16, (t + b) / 2 + 8});
            else if (it.glyph) Glyph(dc, it.glyph, 16, {left, t, left + 16, b}, color);
            Text(dc, it.label, Type::Body, {left + 16 + gap::m, t, w - edge - gap::m, b}, color);
            Text(dc, KeyText(it.key), Type::Caption, {left, t, w - edge - gap::m, b}, look.c.text2, Align::Right);
          }
        }), x, y);
  g.front.Children().InsertAtBottom(g.menu.v);  // under the focus ring
  Animate(g.menu.v, L"Opacity", 0.f, 1.f, kFade);
  Animate(g.menu.v, L"Offset", float3{0, y < a.top ? gap::s : -gap::s, 0}, float3{0, 0, 0}, kEnter);
  if (keyboard) SetOver({nullptr, int(g.menu.first)}, true);
}

void AppMenu(std::wstring const& name, std::wstring const& target) {
  auto open = [&](Act act) { return [name, target, act] { Open(name, target, act); }; };
  std::vector<MenuItem> items{{L"\xE8E5", {}, L"Open", open(Act::Open)}};
  if (!IsPackaged(target)) items.push_back({L"\xE7EF", {}, L"Run as administrator", open(Act::Admin)});
  items.push_back({L"\xE838", {}, L"Open file location", open(Act::Location)});
  auto change = [](auto edit) { return [edit] { edit(g.set.pins), PinsChanged(); }; };
  auto& pins = g.set.pins;
  const size_t at = std::ranges::find_if(pins, [&](Pin const& p) { return p.folder.empty() && p.apps.front() == target; }) - pins.begin();
  if (at < pins.size() && at > 0) items.push_back({L"\xE70E", {}, L"Move up", change([at](auto& p) { MovePin(p, at, at - 1); }), nullptr, {}, true});
  if (at + 1 < pins.size()) items.push_back({L"\xE70D", {}, L"Move down", change([at](auto& p) { MovePin(p, at, at + 2); }), nullptr, {}, at == 0});
  if (Pinned(target)) items.push_back({L"\xE77A", {}, L"Unpin from Start", change([target](auto& p) { Unpin(p, target); }), nullptr, {}, true});
  else if (AppIndex(target) >= 0)  // a Start menu shortcut that is not an app cannot be pinned
    items.push_back({L"\xE718", {}, L"Pin to Start", change([target](auto& p) { p.push_back({L"", {target}}); }), nullptr, {}, true});
  OpenMenu(std::move(items));
}

void PowerMenu() {
  auto item = [](wchar_t const* glyph, wchar_t const* label, Power p, bool line = false) {
    return MenuItem{glyph, {}, label, [p, label] { Do({Kind::Power, label, {}, std::to_wstring(int(p))}); }, nullptr, {}, line};
  };
  std::vector<MenuItem> items{item(L"\xE72E", L"Lock", Power::Lock), item(L"\xF3B1", L"Sign out", Power::SignOut)};
  if (!PowerRestricted()) {
    items.push_back(item(L"\xE708", L"Sleep", Power::Sleep, true));
    if (CanHibernate()) items.push_back(item(L"\xE823", L"Hibernate", Power::Hibernate));
    items.push_back(item(L"\xE7E8", L"Shut down", Power::ShutDown));
    items.push_back(item(L"\xE777", L"Restart", Power::Restart));
  }
  OpenMenu(std::move(items));
}
