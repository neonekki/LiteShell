// The Classic layout: the search box, one list with the pins, the most used apps and every program, the places beside it, and the footer.
#include "ui.h"
#include <set>

static struct {
  List list;
  std::vector<size_t> pins;  // the pins shown, as indexes in g.set.pins; their rows start at firstPin
  int firstPin = 0;
  Plate drop;                // where a dragged pin will land
} v;

static struct {
  wuc::ContainerVisual c{nullptr};
  wuc::SpriteVisual status{nullptr};
  D2D1_RECT_F statusRect{};
  size_t first = 0, last = 0;  // in g.hots
  float y = 0;
} s_foot;

static std::set<std::wstring> s_open;  // the folders that show their contents; all closed at the next opening, as in Windows 7

constexpr float kPlaces = 184;  // the right column

float2 ClassicSize() { return {568, 640}; }

void DropClassic() { v = {}, s_foot = {}; }

bool FoldClassic() { return !s_open.empty() && (s_open.clear(), true); }

static Row AppRow(Entry const& e, std::wstring_view section, float indent = 0) {
  Row r = TextRow({e.icon, nullptr, e.name, {}, {}, 0, 0, indent});
  r.key.insert(0, section);  // the same app can be in several sections
  r.act = [n = e.name, t = e.target] { Open(n, t); };
  r.menu = [n = e.name, t = e.target] { AppMenu(n, t); };
  return r;
}

static Row FolderRow(std::wstring const& name, Bitmap const& icon, std::wstring const& id, float indent, std::function<void()> menu) {
  const bool open = s_open.contains(id);
  Row r = TextRow({icon, L"\xE8B7", name, {}, {}, 0, 0, indent, open ? L"\xE70E" : L"\xE70D"});
  r.key.insert(0, id);
  r.value = open ? L"Folder, open" : L"Folder, closed";
  r.act = [id] {
    if (!s_open.erase(id)) s_open.insert(id);
    Refresh(true);
  };
  r.menu = std::move(menu);
  return r;
}

static void DragPin(size_t pin, Drag what, float y) {
  if (v.pins.empty()) return;
  const float at = y - v.list.view.top + v.list.scroll, h = RowH();
  size_t gap = 0;
  while (gap < v.pins.size() && at > v.list.rows[v.firstPin + gap].y + h / 2) ++gap;
  const size_t to = gap < v.pins.size() ? v.pins[gap] : v.pins.back() + 1;
  const bool moves = to != pin && to != pin + 1;
  v.drop.v.IsVisible(what == Drag::Move && moves);
  const float line = v.list.rows[v.firstPin].y + gap * h;
  v.drop.Put({gap::l, line - 1, v.list.ViewW() - gap::l, line + 1});
  if (what != Drag::Drop || !moves) return;
  MovePin(g.set.pins, pin, to);
  PinsChanged();
}

static void FolderPinMenu(size_t pin) {
  auto change = [pin](auto edit) { return [pin, edit] { edit(g.set.pins, pin), PinsChanged(); }; };
  std::vector<MenuItem> items{{L"\xE8AC", {}, L"Rename", [pin] { StartRename(pin); }},
                              {L"\xE8C6", {}, L"Ungroup", change([](auto& p, size_t at) { Ungroup(p, at); })}};
  if (pin > 0) items.push_back({L"\xE70E", {}, L"Move up", change([](auto& p, size_t at) { MovePin(p, at, at - 1); }), nullptr, {}, true});
  if (pin + 1 < g.set.pins.size()) items.push_back({L"\xE70D", {}, L"Move down", change([](auto& p, size_t at) { MovePin(p, at, at + 2); }), nullptr, {}, pin == 0});
  OpenMenu(std::move(items));
}

static void Programs(std::vector<Node> const& nodes, float indent, std::vector<Row>& out) {
  for (auto& n : nodes) {
    if (!n.folder) {
      out.push_back(AppRow(n.e, L"all", indent));
      continue;
    }
    out.push_back(FolderRow(n.e.name, n.e.icon, n.e.target, indent, nullptr));
    if (s_open.contains(n.e.target)) Programs(n.kids, indent + gap::l, out);
  }
}

void FillClassic(bool slide) {
  std::vector<Row> rows;
  v.pins.clear();
  v.firstPin = 1;
  for (size_t p = 0; p < g.set.pins.size(); ++p) {
    Pin const& pin = g.set.pins[p];
    std::vector<int> found;
    for (auto& target : pin.apps)
      if (const int i = AppIndex(target); i >= 0) found.push_back(i);
    if (found.empty()) continue;  // uninstalled; the pin stays saved in case it comes back
    if (rows.empty()) rows.push_back(Heading(L"Pinned"));
    if (!pin.folder.empty()) {
      const std::wstring id = L"pin\n" + pin.apps.front();
      rows.push_back(FolderRow(pin.folder, nullptr, id, 0, [p] { FolderPinMenu(p); }));
      if (s_open.contains(id))
        for (int i : found) rows.push_back(AppRow(g.apps[i], id, gap::l));
      continue;
    }
    rows.push_back(AppRow(g.apps[found[0]], L"pin"));
  }
  // Pins can be dragged while no folder of them is open: then row and pin numbers match.
  const bool open = std::ranges::any_of(s_open, [](auto const& id) { return id.starts_with(L"pin\n"); });
  for (size_t p = 0, row = 1; p < g.set.pins.size() && !open; ++p) {
    if (std::ranges::none_of(g.set.pins[p].apps, [](auto const& t) { return AppIndex(t) >= 0; })) continue;
    v.pins.push_back(p);
    rows[row++].drag = [p](Drag what, float, float y) { DragPin(p, what, y); };
  }
  if (g.set.mostUsed)
    if (const auto used = MostUsed(6); !used.empty()) {
      rows.push_back(Heading(L"Most used"));
      for (int i : used) rows.push_back(AppRow(g.apps[i], L"used"));
    }
  rows.push_back(Heading(L"All"));
  Programs(g.tree, 0, rows);
  v.list.Set(std::move(rows), slide);
}

static void BuildPlaces(wuc::ContainerVisual const& page, float x, float y) {
  static constexpr struct { wchar_t const *glyph, *name, *target; } kPlaceRows[] = {
      {L"\xE8A5", L"Documents", L"shell:Personal"},   {L"\xE896", L"Downloads", L"shell:Downloads"}, {L"\xE91B", L"Pictures", L"shell:My Pictures"},
      {L"\xEC4F", L"Music", L"shell:My Music"},       {L"\xE714", L"Videos", L"shell:My Video"},     {L"\xE977", L"This PC", L"shell:MyComputerFolder"},
      {L"\xE770", L"Control Panel", L"shell:ControlPanelFolder"}, {L"\xE756", L"Run", L"shell:::{2559a1f3-21d7-11d4-bdaf-00c04f60b9f0}"}};
  const float h = RowH();
  for (auto const& p : kPlaceRows) {
    Place(page, Paint(kPlaces, h, [&](DC* dc) {
            Glyph(dc, p.glyph, 16, {gap::m, 0, gap::m + 16, h}, look.c.text);
            Text(dc, p.name, Type::Body, {gap::m + 16 + gap::m, 0, kPlaces - gap::s, h}, look.c.text);
          }), x, y);
    AddHot({x, y + 2, x + kPlaces, y + h - 2}, p.name, kHome, 2, [&p] { Open(p.name, p.target); });
    y += h;
  }
}

void BuildClassic() {
  const float field = std::round(40 * textScale), top = gap::xl + field + gap::m, bottom = H - FooterH() - gap::s;
  BuildField(g.panel, {gap::xl, gap::xl, W - gap::xl, gap::xl + field}, field / 2, true);
  v.list.Build(g.pages[Home], {gap::s, top, W - gap::xl - kPlaces - gap::m, bottom}, Home, 1);
  v.drop.Build(v.list.body, Accent(), 1);
  v.drop.v.IsVisible(false);
  FillClassic();
  BuildPlaces(g.pages[Home], W - gap::xl - kPlaces, top);
  BuildSearch(g.pages[Find], {gap::s, top - gap::xs, W - gap::s, bottom});
  BuildFooter();
}

// ---- the footer, both layouts

float FooterH() { return std::round((Classic() ? 64.f : 48.f) * std::max(1.f, textScale * .8f)); }

void Say(std::wstring text, bool bad) {
  g.status = std::move(text), g.statusBad = bad;
  if (!s_foot.status) return;
  Repaint(s_foot.status, [](DC* dc) {
    const auto r = s_foot.statusRect;
    Text(dc, g.status, Type::Caption, {0, 0, r.right - r.left, r.bottom - r.top}, g.statusBad ? look.c.critical : look.c.text2, Classic() ? Align::Right : Align::Left);
  });
  if (!g.status.empty()) SetTimer(g.hwnd, kTimerStatus, 4000, nullptr);
}

void BuildFooter() {
  const float h = FooterH(), y = H - h, mid = h / 2;
  s_foot = {};
  s_foot.y = y;
  s_foot.first = g.hots.size();
  s_foot.c = g.comp.CreateContainerVisual();
  Place(g.panel, s_foot.c, 0, y);
  Place(s_foot.c, Paint(W, 1, [](DC* dc) { Fill(dc, {0, 0, W, 1}, 0, look.c.divider); }), 0, 0);
  auto button = [&](float x, wchar_t const* glyph, wchar_t const* name, unsigned pages, std::function<void()> act) {
    IconButton(s_foot.c, {x, mid - 20, x + 40, mid + 20}, glyph, name, pages, 9, std::move(act));
  };
  float left = gap::l;
  if (Classic()) {
    const float w = std::min(W / 2 - gap::xl, 32 + 2 * gap::m + gap::s + TextWidth(g.user, Type::Body));
    Place(s_foot.c, Paint(w, 40, [&](DC* dc) {
            const D2D1_RECT_F av{gap::s, 4, gap::s + 32, 36};
            if (g.avatar) CircleImage(dc, g.avatar.get(), av);
            else {
              Fill(dc, av, 16, Accent());
              Text(dc, std::wstring_view(g.user).substr(0, 1), Type::Strong, av, OnAccent(), Align::Center);
            }
            Text(dc, g.user, Type::Body, {av.right + gap::m, 0, w - gap::xs, 40}, look.c.text);
          }), left, mid - 20);
    AddHot({left, mid - 20, left + w, mid + 20}, g.user + L", account settings", kEvery, 8, [] { Open(L"Account settings", L"ms-settings:yourinfo"); });
    left += w + gap::s;
  }
  float right = W - gap::l - 40;
  button(right, L"\xE7E8", L"Power", kEvery, [] { PowerMenu(); });
  button(right -= 40 + gap::xs, L"\xE713", L"Settings", kEvery, [] { OpenHub(); });
  button(right -= 40 + gap::xs, L"\xE712", L"More actions", kFind, [] { SelectedMenu(); });
  s_foot.last = g.hots.size();
  for (size_t i = s_foot.first; i < s_foot.last; ++i) g.hots[i].r = Move(g.hots[i].r, 0, y);
  s_foot.statusRect = {left, mid - 12, right - gap::s, mid + 12};
  s_foot.status = Paint(s_foot.statusRect.right - left, 24, [](DC*) {});
  Place(s_foot.c, s_foot.status, left, mid - 12);
  Say(g.status, g.statusBad);
}

void MoveFooter(bool slide) {  // to the panel's bottom
  const float y = H - FooterH();
  if (!s_foot.c || y == s_foot.y) return;
  for (size_t i = s_foot.first; i < s_foot.last; ++i) g.hots[i].r = Move(g.hots[i].r, 0, y - s_foot.y);
  s_foot.y = y;
  slide ? Animate(s_foot.c, L"Offset", std::nullopt, Snap(0, y), kMove) : SetNow(s_foot.c, L"Offset", Snap(0, y));
}
