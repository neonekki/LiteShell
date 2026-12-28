// The Classic layout:
// - Lite style (default): compact 480x560 (450x500 compact) two-column Start menu with left scrolling list
//   (Pinned + Most used + Recent) above "All apps >" (switching to A-Z), right user avatar + Places card,
//   and bottom search pill + Settings & Power buttons.
// - Windows 11 style: 664x720 with top search pill, content-layer card list, right Places, and 64 px footer.
#include "ui.h"
#include <set>

constexpr float kPlaces = 200;

static struct {
  List list;
  D2D1_RECT_F listRect{};
  std::vector<size_t> pins;       // visible pin indexes in g.set.pins; rows start at firstPin
  int firstPin = 0;
  float pinsTop = 0, pinsBottom = 0;
  Plate drop, join;               // insertion line or folder-join highlight while dragging
  // A-Z letter index and sticky header
  std::vector<std::pair<wchar_t, int>> letters;  // letter -> row index in list
  std::set<wchar_t> haveLetters;
  wuc::SpriteVisual sticky{nullptr};
  wchar_t stickyChar = 0;
  size_t stickyHot = 0;
  // Letter jump grid overlay inside the list card
  wuc::ContainerVisual grid{nullptr};
  size_t gridFirst = 0, gridLast = 0;
  bool gridOpen = false;
  // Classic Lite: All apps toggle & chrome visuals
  bool allApps = false;
  wuc::ContainerVisual allBtn{nullptr}, backBtn{nullptr};
  size_t allHot = 0, backHot = 0;
  D2D1_RECT_F liteHomeList{}, liteAllList{};
} v;

static struct {
  wuc::ContainerVisual c{nullptr};
  wuc::SpriteVisual status{nullptr};
  D2D1_RECT_F statusRect{};
  size_t first = 0, last = 0;
  float y = 0;
} s_foot;

static std::set<std::wstring> s_open;  // open pin folders; closed on next opening

float2 ClassicSize() {
  if (Lite()) return g.set.compact ? float2{450, 500} : float2{480, 560};
  return {664, 720};
}

void DropClassic() {
  const bool wasAll = v.allApps;
  v = {}, s_foot = {};
  (void)wasAll;
}

static void SetLiteAllApps(bool on);

bool CloseAllApps() {
  if (!v.allApps) return false;
  SetLiteAllApps(false);
  return true;
}

static bool CollapseTree(std::vector<Node>& nodes) {
  bool any = false;
  for (auto& n : nodes) any |= std::exchange(n.open, false), any |= CollapseTree(n.kids);
  return any;
}

bool FoldClassic() {
  const bool had = !s_open.empty() || v.gridOpen || v.allApps || CollapseTree(g.tree);
  s_open.clear();
  CloseLetterGrid();
  if (v.allApps) v.allApps = false;
  return had;
}

static wchar_t LetterOf(std::wstring_view name) {
  for (wchar_t ch : name) {
    if (ch == L' ') continue;
    if (ch >= L'0' && ch <= L'9') return L'#';
    const wchar_t up = towupper(ch);
    if (up >= L'A' && up <= L'Z') return up;
    return L'&';
  }
  return L'#';
}

static void ShowSticky(float scroll) {
  if (!v.sticky) return;
  if (Lite() && !v.allApps) {
    v.sticky.IsVisible(false);
    if (v.stickyHot < g.hots.size()) g.hots[v.stickyHot].off = true;
    return;
  }
  wchar_t active = 0;
  for (auto const& [ch, rowIdx] : v.letters) {
    if (rowIdx >= 0 && rowIdx < int(v.list.rows.size()) && v.list.rows[rowIdx].y <= scroll + 2) active = ch;
    else break;
  }
  const bool show = active != 0 && !v.gridOpen;
  v.sticky.IsVisible(show);
  if (v.stickyHot < g.hots.size()) g.hots[v.stickyHot].off = !show;
  if (!show || active == v.stickyChar) return;
  v.stickyChar = active;
  const float w = v.list.ViewW() - 12, h = std::round(32 * textScale);
  Repaint(v.sticky, [&](DC* dc) {
    Fill(dc, {0, 0, w, h}, ItemRadius(), Fade(0xFF000000 | (Lite() && !look.light && !look.oled ? 0x141416u : look.c.panel.solid), .92f));
    Fill(dc, {0, 0, w, h}, ItemRadius(), look.c.layer);
    const std::wstring s(1, active);
    Text(dc, s, Type::Strong, {gap::l, 0, w - gap::l, h}, AccentText());
  });
}

static void OpenLetterGrid();

bool CloseLetterGrid() {
  if (!v.gridOpen) return false;
  v.gridOpen = false;
  if (v.grid) {
    auto old = std::exchange(v.grid, nullptr);
    Play([&] { Animate(old, L"Opacity", std::nullopt, 0.f, kFade); }, [old] { Remove(old); });
  }
  if (v.gridFirst <= g.hots.size()) {
    for (size_t i = v.gridFirst; i < v.gridLast && i < g.hots.size(); ++i) g.hots[i].off = true;
  }
  if (v.list.clip) v.list.clip.IsVisible(true);
  ShowSticky(v.list.scroll);
  SetOver({});
  return true;
}

static void JumpToLetter(wchar_t ch) {
  CloseLetterGrid();
  for (auto const& [l, rowIdx] : v.letters) {
    if (l == ch && rowIdx >= 0 && rowIdx < int(v.list.rows.size())) {
      v.list.Scroll(v.list.rows[rowIdx].y, true);
      if (rowIdx + 1 < int(v.list.rows.size()) && !v.list.rows[rowIdx + 1].rest) SetOver({&v.list, rowIdx + 1}, g.ring);
      return;
    }
  }
}

static void OpenLetterGrid() {
  if (v.gridOpen || !g.pages[Home]) return;
  CloseMenu();
  v.gridOpen = true;
  if (v.list.clip) v.list.clip.IsVisible(false);
  ShowSticky(v.list.scroll);
  const auto r = Lite() ? v.liteAllList : v.listRect;
  const float w = r.right - r.left, h = r.bottom - r.top;
  v.grid = g.comp.CreateContainerVisual();
  v.grid.Size({w, h});
  Place(g.pages[Home], v.grid, r.left, r.top);
  static constexpr wchar_t kGridChars[] = L"#ABCDEFGHIJKLMNOPQRSTUVWXYZ&";
  constexpr int cols = 4, rowsCount = 7;
  const float pad = Lite() ? gap::s : gap::l;
  const float cellW = std::floor((w - 2 * pad - (cols - 1) * gap::xs) / cols);
  const float cellH = std::min(52.f, std::floor((h - 2 * pad - (rowsCount - 1) * gap::xs) / rowsCount));
  const float startY = std::floor((h - (rowsCount * cellH + (rowsCount - 1) * gap::xs)) / 2);
  v.gridFirst = g.hots.size();
  Place(v.grid, Paint(w, h, [&](DC* dc) {
          for (int i = 0; i < 28; ++i) {
            const wchar_t ch = kGridChars[i];
            const bool has = v.haveLetters.contains(ch);
            const float cx = pad + (i % cols) * (cellW + gap::xs), cy = startY + (i / cols) * (cellH + gap::xs);
            if (has) Fill(dc, {cx, cy, cx + cellW, cy + cellH}, ItemRadius(), look.c.card);
            const std::wstring s(1, ch);
            Text(dc, s, Type::Subtitle, {cx, cy, cx + cellW, cy + cellH}, has ? look.c.text : look.c.text3, Align::Center);
          }
        }), 0, 0);
  for (int i = 0; i < 28; ++i) {
    const wchar_t ch = kGridChars[i];
    const bool has = v.haveLetters.contains(ch);
    const float cx = r.left + pad + (i % cols) * (cellW + gap::xs), cy = r.top + startY + (i / cols) * (cellH + gap::xs);
    Hot& hot = AddHot({cx, cy, cx + cellW, cy + cellH}, std::wstring(1, ch), kHome, 1, [ch, has] {
      if (has) JumpToLetter(ch);
    });
    hot.disabled = !has;
    hot.off = !has;
  }
  v.gridLast = g.hots.size();
  Animate(v.grid, L"Opacity", 0.f, 1.f, kFade);
  Animate(v.grid, L"Offset", float3{r.left, r.top + gap::s, 0}, Snap(r.left, r.top), kEnter);
}

static void AutoScrollDrag(float y) {
  const float edge = 32.f;
  if (y < v.list.view.top + edge) v.list.Scroll(v.list.scroll - 16.f, false);
  else if (y > v.list.view.bottom - edge) v.list.Scroll(v.list.scroll + 16.f, false);
}

static void DragPin(size_t pin, Drag what, float y) {
  if (v.pins.empty()) return;
  if (what == Drag::Cancel) {
    v.drop.v.IsVisible(false), v.join.v.IsVisible(false);
    return;
  }
  AutoScrollDrag(y);
  const float at = y - v.list.view.top + v.list.scroll, h = RowH();
  const float firstY = v.list.rows[v.firstPin].y;
  int joinRow = -1;
  size_t joinPin = 0;
  for (size_t k = 0; k < v.pins.size(); ++k) {
    const int rIdx = v.firstPin + int(k);
    const float ry = v.list.rows[rIdx].y;
    if (v.pins[k] != pin && at >= ry + h * .25f && at <= ry + h * .75f) {
      joinRow = rIdx, joinPin = v.pins[k];
      break;
    }
  }
  if (joinRow >= 0) {
    v.drop.v.IsVisible(false);
    v.join.v.IsVisible(what == Drag::Move);
    const float ry = v.list.rows[joinRow].y;
    v.join.Put({gap::xs, ry + 2, v.list.ViewW() - gap::xs, ry + h - 2});
    if (what == Drag::Drop) {
      JoinPins(g.set.pins, pin, joinPin);
      PinsChanged();
    }
    return;
  }
  v.join.v.IsVisible(false);
  size_t gap = 0;
  while (gap < v.pins.size() && at > v.list.rows[v.firstPin + gap].y + h / 2) ++gap;
  const size_t to = gap < v.pins.size() ? v.pins[gap] : v.pins.back() + 1;
  const bool moves = to != pin && to != pin + 1;
  v.drop.v.IsVisible(what == Drag::Move && moves);
  const float line = firstY + gap * h;
  v.drop.Put({gap::l, line - 1, v.list.ViewW() - gap::l, line + 1});
  if (what != Drag::Drop || !moves) return;
  MovePin(g.set.pins, pin, to);
  PinsChanged();
}

static void DragAppToPins(std::wstring const& target, Drag what, float y) {
  if (Pinned(target)) return;
  if (what == Drag::Cancel) {
    v.drop.v.IsVisible(false), v.join.v.IsVisible(false);
    return;
  }
  AutoScrollDrag(y);
  const float at = y - v.list.view.top + v.list.scroll, h = RowH();
  const bool overPins = at >= v.pinsTop && at <= v.pinsBottom + h;
  v.join.v.IsVisible(false);
  if (!overPins) {
    v.drop.v.IsVisible(false);
    return;
  }
  size_t gap = 0;
  if (!v.pins.empty()) {
    while (gap < v.pins.size() && at > v.list.rows[v.firstPin + gap].y + h / 2) ++gap;
  }
  const float line = v.pins.empty() ? v.pinsBottom : v.list.rows[v.firstPin].y + gap * h;
  v.drop.v.IsVisible(what == Drag::Move);
  v.drop.Put({gap::l, line - 1, v.list.ViewW() - gap::l, line + 1});
  if (what != Drag::Drop) return;
  const size_t pos = gap < v.pins.size() ? v.pins[gap] : g.set.pins.size();
  g.set.pins.insert(g.set.pins.begin() + std::min(pos, g.set.pins.size()), {L"", {target}});
  PinsChanged();
}

static Row DividerRow(std::wstring key) {
  Row r;
  r.key = std::move(key);
  r.rest = true;
  r.h = 11.f;
  r.paint = [](DC* dc, float w) { Fill(dc, {10, 5, w - 10, 6}, 0, look.c.divider); };
  return r;
}

static Row AppRow(Entry const& e, std::wstring_view section, float indent = 0, bool allowDragPin = false) {
  Row r = TextRow({e.icon, nullptr, e.name, {}, {}, 0, 0, indent});
  r.key.insert(0, section);
  r.act = [n = e.name, t = e.target] { Open(n, t); };
  r.menu = [n = e.name, t = e.target] { AppMenu(n, t); };
  if (allowDragPin) r.drag = [t = e.target](Drag what, float, float y) { DragAppToPins(t, what, y); };
  return r;
}

static Row RecentFileRow(Entry const& e) {
  Row r = TextRow({e.icon, L"\xE8A5", e.name, {}, Lite() ? L"" : e.when});
  r.key.insert(0, L"rec");
  r.act = [n = e.name, t = e.target] { Do({Kind::File, n, {}, t}, Act::Open); };
  r.menu = [n = e.name, t = e.target] {
    OpenMenu({
        {L"\xE8A7", {}, L"Open", [n, t] { Do({Kind::File, n, {}, t}, Act::Open); }},
        {L"\xE838", {}, L"Open file location", [n, t] { Do({Kind::File, n, {}, t}, Act::Location); }},
        {L"\xE8C8", {}, L"Copy path", [t] { CopyClipboardText(t) ? Say(L"Copied") : Say(L"Clipboard busy", true); }, nullptr, {}, true},
    });
  };
  return r;
}

static Row FolderRow(std::wstring const& name, Bitmap const& icon, std::wstring const& id, float indent, std::function<void()> menu) {
  const bool open = s_open.contains(id);
  Row r = TextRow({icon, L"\xE8B7", name, {}, {}, 0, 0, indent, open ? L"\xE70E" : (Lite() ? L"\xE76C" : L"\xE70D")});
  r.key.insert(0, id);
  r.value = open ? L"Folder, open" : L"Folder, closed";
  r.expanded = open ? 1 : 0;
  r.act = [id] {
    if (!s_open.erase(id)) s_open.insert(id);
    Refresh(true);
  };
  r.menu = std::move(menu);
  return r;
}

static void FolderPinMenu(size_t pin, std::wstring const& id) {
  auto change = [pin](auto edit) { return [pin, edit] { edit(g.set.pins, pin), PinsChanged(); }; };
  const bool open = s_open.contains(id);
  std::vector<MenuItem> items{
      {open ? L"\xE70E" : L"\xE70D", {}, open ? L"Close" : L"Open", [id] {
         if (!s_open.erase(id)) s_open.insert(id);
         Refresh(true);
       }},
      {L"\xE8AC", {}, L"Rename", [pin] { StartRename(pin); }},
      {L"\xE8C6", {}, L"Ungroup", change([](auto& p, size_t at) { Ungroup(p, at); })},
  };
  bool sep = true;
  if (pin > 0) {
    items.push_back({L"\xE74A", {}, L"Move to top", change([](auto& p, size_t at) { MovePin(p, at, 0); }), nullptr, {}, std::exchange(sep, false)});
    items.push_back({L"\xE70E", {}, L"Move up", change([](auto& p, size_t at) { MovePin(p, at, at - 1); }), nullptr, {}, std::exchange(sep, false)});
  }
  if (pin + 1 < g.set.pins.size())
    items.push_back({L"\xE70D", {}, L"Move down", change([](auto& p, size_t at) { MovePin(p, at, at + 2); }), nullptr, {}, std::exchange(sep, false)});
  OpenMenu(std::move(items));
}

static Row LetterHeading(wchar_t ch) {
  Row r;
  const std::wstring s(1, ch);
  r.name = s + L", jump to letter";
  r.key = L"let:" + s;
  r.role = ROLE_SYSTEM_PUSHBUTTON;
  r.h = std::round(32 * textScale);
  r.paint = [s, h = r.h](DC* dc, float w) { Text(dc, s, Type::Strong, {gap::l, 0, w - gap::l, h}, AccentText()); };
  r.act = [] { OpenLetterGrid(); };
  return r;
}

static void SetLiteAllApps(bool on) {
  if (v.allApps == on || !Lite()) return;
  CloseLetterGrid();
  v.allApps = on;
  const D2D1_RECT_F r = on ? v.liteAllList : v.liteHomeList;
  if (v.list.clip) {
    v.list.view = r;
    v.list.clip.Offset(Snap(r.left, r.top));
    v.list.clip.Size({v.list.ViewW(), v.list.ViewH()});
    v.list.track.Put({v.list.ViewW() - 12, 0, v.list.ViewW(), v.list.ViewH()});
    v.list.Scroll(0, false);
  }
  if (v.allBtn) v.allBtn.IsVisible(!on);
  if (v.backBtn) v.backBtn.IsVisible(on);
  if (v.allHot < g.hots.size()) g.hots[v.allHot].off = on;
  if (v.backHot < g.hots.size()) g.hots[v.backHot].off = !on;
  if (v.sticky) v.sticky.Offset(Snap(r.left, r.top));
  if (v.stickyHot < g.hots.size()) {
    const float stickyH = std::round(32 * textScale);
    g.hots[v.stickyHot].r = {r.left, r.top, r.right - 12, r.top + stickyH};
  }
  SetOver({});
  FillClassic(true);
}

static void AppendTreeNodes(std::vector<Node>& nodes, float indent, std::vector<Row>& rows) {
  for (auto& n : nodes) {
    if (!n.folder) {
      Row r = AppRow(n.e, L"tree", indent, false);
      rows.push_back(std::move(r));
      continue;
    }
    Row r = TextRow({n.e.icon, L"\xE8B7", n.e.name, {}, {}, 0, 0, indent, n.open ? L"\xE70D" : L"\xE76C"});
    r.key = L"tdir\n" + n.e.target + (n.open ? L"\n1" : L"\n0");
    r.value = n.open ? L"Folder, open" : L"Folder, closed";
    r.expanded = n.open ? 1 : 0;
    Node* ptr = &n;
    r.act = [ptr] {
      ptr->open = !ptr->open;
      Refresh(true);
    };
    r.menu = [t = n.e.target, name = n.e.name] {
      OpenMenu({{L"\xE838", {}, L"Open folder in Explorer", [name, t] { Open(name, t); }}});
    };
    rows.push_back(std::move(r));
    if (n.open) AppendTreeNodes(n.kids, indent + 16.f, rows);
  }
}

void FillClassic(bool slide) {
  std::vector<Row> rows;
  v.pins.clear();
  v.letters.clear();
  v.haveLetters.clear();

  if (Lite()) {
    if (v.allApps) {
      // A-Z All apps list inside Classic Lite's left column
      wchar_t curLetter = 0;
      for (auto const& app : g.apps) {
        const wchar_t ch = LetterOf(app.name);
        if (ch != curLetter) {
          curLetter = ch;
          v.haveLetters.insert(ch);
          v.letters.push_back({ch, int(rows.size())});
          rows.push_back(LetterHeading(ch));
        }
        rows.push_back(AppRow(app, L"all", 0, false));
      }
      v.list.Set(std::move(rows), slide);
      v.stickyChar = 0;
      ShowSticky(v.list.scroll);
      return;
    }

    // Classic Lite Home: no pinned section — Most used apps on top, thin divider, then Start menu Programs (apps + expandable folders).
    if (g.set.mostUsed) {
      std::vector<int> used = MostUsed(6);
      static constexpr wchar_t const* kClassicTools[] = {L"Notepad", L"Task Manager", L"Paint", L"Command Prompt",
                                                         L"Snipping Tool", L"Calculator", L"File Explorer"};
      for (auto name : kClassicTools) {
        if (used.size() >= 6) break;
        for (size_t i = 0; i < g.apps.size(); ++i)
          if (g.apps[i].name == name && std::ranges::find(used, int(i)) == used.end()) {
            used.push_back(int(i));
            break;
          }
      }
      for (int i : used) rows.push_back(AppRow(g.apps[i], L"used", 0, false));
    }
    if (!g.tree.empty()) {
      if (!rows.empty()) rows.push_back(DividerRow(L"div-tree"));
      AppendTreeNodes(g.tree, 0, rows);
    } else if (rows.empty()) {
      for (size_t i = 0; i < std::min<size_t>(g.apps.size(), 12); ++i) rows.push_back(AppRow(g.apps[i], L"top", 0, false));
    }
    v.list.Set(std::move(rows), slide);
    v.stickyChar = 0;
    ShowSticky(v.list.scroll);
    return;
  }

  // ---- Windows 11 style Classic list
  rows.push_back(Heading(L"Pinned"));
  v.firstPin = int(rows.size());
  v.pinsTop = rows[0].h;
  size_t pinCount = 0;
  for (size_t p = 0; p < g.set.pins.size(); ++p) {
    Pin const& pin = g.set.pins[p];
    std::vector<int> found;
    for (auto& target : pin.apps)
      if (const int i = AppIndex(target); i >= 0) found.push_back(i);
    if (found.empty()) continue;
    ++pinCount;
    if (!pin.folder.empty()) {
      const std::wstring id = L"pin\n" + pin.apps.front();
      rows.push_back(FolderRow(pin.folder, nullptr, id, 0, [p, id] { FolderPinMenu(p, id); }));
      if (s_open.contains(id))
        for (int i : found) rows.push_back(AppRow(g.apps[i], id, gap::l));
      continue;
    }
    rows.push_back(AppRow(g.apps[found[0]], L"pin"));
  }
  if (pinCount == 0) {
    Row quiet;
    quiet.name = L"Right-click an app to pin it to Start";
    quiet.key = L"empty-pins";
    quiet.rest = true;
    quiet.h = RowH();
    quiet.paint = [h = quiet.h](DC* dc, float w) { Text(dc, L"Right-click an app to pin it to Start", Type::Caption, {gap::l, 0, w - gap::l, h}, look.c.text2); };
    rows.push_back(std::move(quiet));
  }
  v.pinsBottom = v.pinsTop + float(rows.size() - v.firstPin) * RowH();
  const bool open = std::ranges::any_of(s_open, [](auto const& id) { return id.starts_with(L"pin\n"); });
  for (size_t p = 0, row = size_t(v.firstPin); p < g.set.pins.size() && !open; ++p) {
    if (std::ranges::none_of(g.set.pins[p].apps, [](auto const& t) { return AppIndex(t) >= 0; })) continue;
    v.pins.push_back(p);
    rows[row++].drag = [p](Drag what, float, float y) { DragPin(p, what, y); };
  }
  if (g.set.mostUsed)
    if (const auto used = MostUsed(6); !used.empty()) {
      rows.push_back(Heading(L"Most used"));
      for (int i : used) rows.push_back(AppRow(g.apps[i], L"used", 0, true));
    }
  if (g.set.recent && !g.recent.empty()) {
    rows.push_back(Heading(L"Recent"));
    for (size_t i = 0; i < std::min<size_t>(g.recent.size(), 6); ++i) rows.push_back(RecentFileRow(g.recent[i]));
  }
  rows.push_back(Heading(L"All"));
  wchar_t curLetter = 0;
  for (auto const& app : g.apps) {
    const wchar_t ch = LetterOf(app.name);
    if (ch != curLetter) {
      curLetter = ch;
      v.haveLetters.insert(ch);
      v.letters.push_back({ch, int(rows.size())});
      rows.push_back(LetterHeading(ch));
    }
    rows.push_back(AppRow(app, L"all", 0, true));
  }
  v.list.Set(std::move(rows), slide);
  v.stickyChar = 0;
  ShowSticky(v.list.scroll);
}

static void BuildPlaces(wuc::ContainerVisual const& page, float x, float y) {
  struct Fallback { wchar_t const *name, *target, *glyph; bool sep; };
  static constexpr Fallback kFallback[] = {
      {L"Documents", L"shell:Personal", L"\xE8A5", false},
      {L"Downloads", L"shell:Downloads", L"\xE896", false},
      {L"Pictures", L"shell:My Pictures", L"\xE91B", false},
      {L"Music", L"shell:My Music", L"\xEC4F", false},
      {L"Videos", L"shell:My Video", L"\xE714", false},
      {L"This PC", L"shell:MyComputerFolder", L"\xE977", true},
      {L"Control Panel", L"shell:ControlPanelFolder", L"\xE770", false},
      {L"Run", L"shell:::{2559a1f3-21d7-11d4-bdaf-00c04f60b9f0}", L"\xE756", false},
  };
  const float h = RowH(), iconSz = g.set.compact ? 20.f : 22.f;
  auto drawPlace = [&](std::wstring const& name, std::wstring const& target, wchar_t const* glyph, Bitmap const& icon, bool sep) {
    if (sep) {
      y += gap::xs;
      Place(page, Paint(kPlaces - 2 * gap::m, 1, [](DC* dc) { Fill(dc, {0, 0, kPlaces - 2 * gap::m, 1}, 0, look.c.divider); }), x + gap::m, y);
      y += gap::xs + 1;
    }
    Place(page, Paint(kPlaces, h, [&, name, glyph, icon, iconSz, h](DC* dc) {
            const float iy = (h - iconSz) / 2;
            if (icon) Image(dc, icon.get(), {gap::m, iy, gap::m + iconSz, iy + iconSz});
            else Glyph(dc, glyph, 16, {gap::m, 0, gap::m + iconSz, h}, look.c.text);
            Text(dc, name, Type::Body, {gap::m + iconSz + gap::m, 0, kPlaces - gap::s, h}, look.c.text);
          }), x, y);
    AddHot({x, y + 2, x + kPlaces, y + h - 2}, name, kHome, 2, [name, target] { Open(name, target); });
    y += h;
  };
  if (!g.places.empty()) {
    for (auto const& p : g.places) drawPlace(p.name, p.target, p.glyph, p.icon, p.sep);
  } else {
    for (auto const& f : kFallback) drawPlace(f.name, f.target, f.glyph, nullptr, f.sep);
  }
}

static void BuildLiteSide(wuc::ContainerVisual const& page, float x, float top, float sw, float bottom) {
  static constexpr struct { wchar_t const *glyph, *name, *target; } kLitePlaces[] = {
      {L"\xE8A5", L"Documents", L"shell:Personal"},
      {L"\xE896", L"Downloads", L"shell:Downloads"},
      {L"\xE91B", L"Pictures", L"shell:My Pictures"},
      {L"\xEC4F", L"Music", L"shell:My Music"},
      {L"\xE714", L"Videos", L"shell:My Video"},
      {L"\xE977", L"This PC", L"shell:MyComputerFolder"},
      {L"\xE713", L"Windows Settings", L"ms-settings:"},
      {L"\xE756", L"Run...", L"shell:::{2559a1f3-21d7-11d4-bdaf-00c04f60b9f0}"},
  };
  // User header at top of right column (avatar + semibold username)
  const float avSz = g.set.compact ? 34.f : 38.f;
  const float userH = avSz + 6.f;
  Place(page, Paint(sw, userH, [&](DC* dc) {
          const D2D1_RECT_F av{3, 3, 3 + avSz, 3 + avSz};
          if (g.avatar) CircleImage(dc, g.avatar.get(), av);
          else {
            Fill(dc, av, avSz / 2, Accent());
            Text(dc, std::wstring_view(g.user).substr(0, 1), Type::Strong, av, OnAccent(), Align::Center);
          }
          Text(dc, g.user, Type::Strong, {av.right + 10, 0, sw - 4, userH}, look.c.text);
        }), x, top);
  Hot& uh = AddHot({x, top, x + sw, top + userH}, g.user + L", account menu", kHome, 2, [] { AccountMenu(); });
  uh.radius = ItemRadius();

  // Translucent rounded Places card filling down to level with the All apps row (borderless like original Classic)
  const float cardTop = top + userH + 8.f;
  const float cardH = std::max(120.f, bottom - cardTop);
  Place(page, Paint(sw, cardH, [sw, cardH](DC* dc) {
          Fill(dc, {0, 0, sw, cardH}, 16.f, look.c.layer);
          if (look.highContrast) Outline(dc, {0, 0, sw, cardH}, 16.f, look.c.text);
        }), x, cardTop);

  const float innerPad = 6.f;
  const float pitch = (cardH - 2 * innerPad) / float(std::size(kLitePlaces));
  for (size_t i = 0; i < std::size(kLitePlaces); ++i) {
    const auto& p = kLitePlaces[i];
    // Prefer localized shell name when available in g.places
    std::wstring label = p.name;
    for (auto const& gp : g.places)
      if (!_wcsicmp(gp.target.c_str(), p.target)) {
        label = gp.name;
        break;
      }
    const float ry = cardTop + innerPad + float(i) * pitch;
    Place(page, Paint(sw, pitch, [sw, pitch, glyph = p.glyph, label](DC* dc) {
            Glyph(dc, glyph, 15, {12, 0, 32, pitch}, look.c.text);
            Text(dc, label, Type::Body, {40, 0, sw - 10, pitch}, look.c.text);
          }), x, ry);
    Hot& h = AddHot({x + 4, ry + 1, x + sw - 4, ry + pitch - 1}, label, kHome, 2, [label, target = std::wstring(p.target)] { Open(label, target); });
    h.radius = ItemRadius();
  }
}

static void BuildClassicLite() {
  const float pad = g.set.compact ? 12.f : 18.f;
  const float gapY = g.set.compact ? 8.f : 10.f;
  const float footH = std::round((g.set.compact ? 38.f : 42.f) * std::max(1.f, textScale * .85f));
  const float footY = H - pad - footH;
  const float bottom = footY - gapY;
  const float cw = W - 2 * pad;
  const float lw = g.set.compact ? 252.f : 272.f;
  const float rowH = RowH();

  // Bottom row: rounded pill search bar + Settings gear + Power button (always visible on Home & Search)
  const float btnSz = std::min(footH, 38.f), btnGap = 4.f;
  const float powerX = W - pad - btnSz;
  const float gearX = powerX - btnGap - btnSz;
  const float fieldW = gearX - pad - 10.f;
  BuildField(g.panel, {pad, footY, pad + fieldW, footY + footH}, footH / 2, true);

  s_foot = {};
  s_foot.y = footY;
  s_foot.first = g.hots.size();
  const float btnY = footY + (footH - btnSz) / 2;
  Hot& gear = IconButton(g.panel, {gearX, btnY, gearX + btnSz, btnY + btnSz}, L"\xE713", L"Settings", kEvery, 9, [] { OpenHub(); });
  gear.radius = btnSz / 2;
  gear.tooltip = L"Settings";
  Hot& pwr = IconButton(g.panel, {powerX, btnY, powerX + btnSz, btnY + btnSz}, L"\xE7E8", L"Power", kEvery, 9, [] { PowerMenu(); });
  pwr.radius = btnSz / 2;
  pwr.tooltip = L"Power";
  s_foot.last = g.hots.size();
  s_foot.statusRect = {pad + fieldW - 140, footY, pad + fieldW - 34, footY + footH};
  s_foot.status = Paint(106, footH, [](DC*) {});
  Place(g.panel, s_foot.status, s_foot.statusRect.left, s_foot.statusRect.top);
  Say(g.status, g.statusBad);

  // Left column list geometry: Home reserves space for bottom "All apps >"; All apps reserves top "<- All apps"
  const float allY = bottom - rowH;
  v.liteHomeList = {pad, pad, pad + lw, allY - 8.f};
  v.liteAllList = {pad, pad + rowH + 6.f, pad + lw, bottom};
  v.listRect = v.allApps ? v.liteAllList : v.liteHomeList;

  v.list.Build(g.pages[Home], v.listRect, Home, 1);
  v.list.onScroll = [](float s) { ShowSticky(s); };
  v.drop.Build(v.list.body, Accent(), 1);
  v.drop.v.IsVisible(false);
  v.join.Build(v.list.body, Accent(), ItemRadius(), 2);
  v.join.v.IsVisible(false);

  // Sticky letter header for All apps mode
  const float stickyH = std::round(32 * textScale);
  v.sticky = Paint(v.list.ViewW() - 12, stickyH, [](DC*) {});
  v.sticky.IsVisible(false);
  Place(g.pages[Home], v.sticky, v.listRect.left, v.listRect.top);
  v.stickyHot = g.hots.size();
  Hot& sh = AddHot({v.listRect.left, v.listRect.top, v.listRect.right - 12, v.listRect.top + stickyH}, L"Jump to letter", kHome, 1, [] { OpenLetterGrid(); });
  sh.off = true;

  // Bottom "All apps >" row (shown in Home mode)
  v.allBtn = g.comp.CreateContainerVisual();
  Place(g.pages[Home], v.allBtn, pad, allY - 6.f);
  Place(v.allBtn, Paint(lw, rowH + 6.f, [lw, rowH](DC* dc) {
          Fill(dc, {10, 0, lw - 10, 1}, 0, look.c.divider);
          const float by = 6.f;
          Fill(dc, {12, by + rowH / 2 - 12, 36, by + rowH / 2 + 12}, 6.f, look.c.card);
          Glyph(dc, L"\xE71D", 13, {12, by, 36, by + rowH}, look.c.text);
          Text(dc, L"All apps", Type::Body, {48, by, lw - 28, by + rowH}, look.c.text);
          Glyph(dc, L"\xE76C", 10, {lw - 26, by, lw - 10, by + rowH}, look.c.text2);
        }), 0, 0);
  v.allHot = g.hots.size();
  Hot& ah = AddHot({pad + 4, allY + 2, pad + lw - 4, allY + rowH - 2}, L"All apps", kHome, 1, [] { SetLiteAllApps(true); });
  ah.off = v.allApps;
  v.allBtn.IsVisible(!v.allApps);

  // Top "<- All apps" back row (shown in All apps mode)
  v.backBtn = g.comp.CreateContainerVisual();
  Place(g.pages[Home], v.backBtn, pad, pad);
  Place(v.backBtn, Paint(lw, rowH + 5.f, [lw, rowH](DC* dc) {
          Glyph(dc, L"\xE72B", 14, {12, 0, 32, rowH}, look.c.text);
          Text(dc, L"All apps", Type::Strong, {42, 0, lw - 12, rowH}, look.c.text);
          Fill(dc, {10, rowH + 3, lw - 10, rowH + 4}, 0, look.c.divider);
        }), 0, 0);
  v.backHot = g.hots.size();
  Hot& bh = AddHot({pad + 4, pad + 2, pad + lw - 4, pad + rowH - 2}, L"Back", kHome, 1, [] { SetLiteAllApps(false); });
  bh.off = !v.allApps;
  v.backBtn.IsVisible(v.allApps);

  // Right column: avatar + Places card
  const float sideX = pad + lw + 12.f;
  const float sideW = std::max(120.f, cw - lw - 12.f);
  BuildLiteSide(g.pages[Home], sideX, pad, sideW, bottom);

  FillClassic();
  BuildSearch(g.pages[Find], {pad, pad, W - pad, bottom});
}

void BuildClassic() {
  if (Lite()) return BuildClassicLite();
  const float field = std::round(40 * textScale), top = gap::xl + field + gap::l, bottom = H - FooterH() - gap::m;
  BuildField(g.panel, {gap::xl, gap::xl, W - gap::xl, gap::xl + field}, field / 2, true);
  const float listW = std::max(240.f, W - 2 * gap::xl - kPlaces - gap::xl);
  v.listRect = {gap::xl, top, gap::xl + listW, bottom};
  // Content layer card behind the scrolling list
  Place(g.pages[Home], Paint(listW, bottom - top, [&](DC* dc) {
          Fill(dc, {0, 0, listW, bottom - top}, kPanelRadius, look.c.layer);
          Outline(dc, {0, 0, listW, bottom - top}, kPanelRadius, look.c.cardStroke);
        }), v.listRect.left, v.listRect.top);
  v.list.Build(g.pages[Home], {v.listRect.left + gap::xs, v.listRect.top + gap::xs, v.listRect.right - gap::xs, v.listRect.bottom - gap::xs}, Home, 1);
  v.list.onScroll = [](float s) { ShowSticky(s); };
  v.drop.Build(v.list.body, Accent(), 1);
  v.drop.v.IsVisible(false);
  v.join.Build(v.list.body, Accent(), kRadius, 2);
  v.join.v.IsVisible(false);
  // Sticky letter header overlaid at top of list
  const float stickyH = std::round(32 * textScale);
  v.sticky = Paint(v.list.ViewW() - 12, stickyH, [](DC*) {});
  v.sticky.IsVisible(false);
  Place(g.pages[Home], v.sticky, v.list.view.left, v.list.view.top);
  v.stickyHot = g.hots.size();
  Hot& sh = AddHot({v.list.view.left, v.list.view.top, v.list.view.right - 12, v.list.view.top + stickyH}, L"Jump to letter", kHome, 1, [] { OpenLetterGrid(); });
  sh.off = true;

  FillClassic();
  BuildPlaces(g.pages[Home], v.listRect.right + gap::xl, top);
  BuildSearch(g.pages[Find], {gap::xl, top - gap::xs, W - gap::xl, bottom});
  BuildFooter();
}

// ---- the footer (Windows 11 Classic only; Lite Classic integrates search + buttons at bottom)

float FooterH() { return Classic() && !Lite() ? std::round(64.f * std::max(1.f, textScale * .8f)) : 0.f; }

void Say(std::wstring text, bool bad) {
  g.status = std::move(text), g.statusBad = bad;
  if (!s_foot.status) return;
  Repaint(s_foot.status, [](DC* dc) {
    const auto r = s_foot.statusRect;
    Text(dc, g.status, Type::Caption, {0, 0, r.right - r.left, r.bottom - r.top}, g.statusBad ? look.c.critical : look.c.text2, Align::Right);
  });
  if (!g.status.empty()) SetTimer(g.hwnd, kTimerStatus, 4000, nullptr);
}

void BuildFooter() {
  s_foot = {};
  if (!Classic() || Lite()) return;
  const float h = FooterH(), y = H - h, mid = h / 2;
  s_foot.y = y;
  s_foot.first = g.hots.size();
  s_foot.c = g.comp.CreateContainerVisual();
  Place(g.panel, s_foot.c, 0, y);
  Place(s_foot.c, Paint(W, 1, [](DC* dc) { Fill(dc, {0, 0, W, 1}, 0, look.c.divider); }), 0, 0);
  auto button = [&](float x, wchar_t const* glyph, wchar_t const* name, unsigned pages, std::function<void()> act) {
    Hot& hb = IconButton(s_foot.c, {x, mid - 20, x + 40, mid + 20}, glyph, name, pages, 9, std::move(act));
    hb.tooltip = name;
  };
  float left = gap::xl;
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
  AddHot({left, mid - 20, left + w, mid + 20}, g.user + L", account menu", kEvery, 8, [] { AccountMenu(); });
  left += w + gap::s;
  float right = W - gap::xl - 40;
  button(right, L"\xE7E8", L"Power", kEvery, [] { PowerMenu(); });
  button(right -= 40 + gap::xs, L"\xE713", L"Settings", kEvery, [] { OpenHub(); });
  s_foot.last = g.hots.size();
  for (size_t i = s_foot.first; i < s_foot.last; ++i) g.hots[i].r = Move(g.hots[i].r, 0, y);
  s_foot.statusRect = {left, mid - 12, right - gap::s, mid + 12};
  s_foot.status = Paint(std::max(1.f, s_foot.statusRect.right - left), 24, [](DC*) {});
  Place(s_foot.c, s_foot.status, left, mid - 12);
  Say(g.status, g.statusBad);
}

void MoveFooter(bool slide) {
  const float y = H - FooterH();
  if (!s_foot.c || y == s_foot.y) return;
  for (size_t i = s_foot.first; i < s_foot.last; ++i) g.hots[i].r = Move(g.hots[i].r, 0, y - s_foot.y);
  s_foot.y = y;
  slide ? Animate(s_foot.c, L"Offset", std::nullopt, Snap(0, y), kMove) : SetNow(s_foot.c, L"Offset", Snap(0, y));
}
