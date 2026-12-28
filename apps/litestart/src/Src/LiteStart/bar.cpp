// The Bar layout:
// - Lite style (default): sleek 640px (580px compact) floating search bar with Settings & Power buttons.
//   Opens compact (just the bar), grows smoothly to fit search results (or Pinned/Recent on Down) in a single column.
// - Windows 11 style: opens 640x152 with horizontal pinned/recent shelf, grows to 760x560 two-column search.
#include "ui.h"

namespace {
constexpr float kSmallW = 640, kBigW = 760, kBigH = 560;
constexpr float kTileW = 80, kTileH = 76, kTileGap = 8;

struct ShelfItem {
  std::wstring name, target;
  Bitmap icon;
  bool isFolder = false;
  size_t pinIdx = 0;
  bool isFile = false;
};

struct {
  wuc::ContainerVisual shelfClip{nullptr}, shelfRow{nullptr};
  wuc::SpriteVisual divider{nullptr};
  List homeList;  // Bar Lite: single-column Pinned + Recent list when Down is pressed on empty box
  size_t moreHot = 0, gearHot = 0, powerHot = 0;
  size_t shelfFirst = 0, shelfCount = 0;
  std::vector<ShelfItem> items;
  int shelfFirstCol = 0;  // first visible tile index (whole-tile scrolling, never half-clipped)
  int visibleCols = 7;
  float shelfX = gap::l, shelfW = 608;
  int shelfSel = -1;
  bool expanded = false;  // Down pressed while box is empty
  float liteSearchH = 0;  // Bar Lite: current desired search content height
} v;

float FieldH() {
  if (Lite()) return std::round((g.set.compact ? 46.f : 54.f) * textScale);
  return std::round(56 * textScale);
}
float ShelfH() { return std::round(96 * std::max(1.f, textScale * .85f)); }
float SmallH() { return FieldH() + 1 + ShelfH(); }
float MaxW(float want) { return std::min(want, std::floor((g.work.right - g.work.left) / g.scale - 2 * gap::m)); }
float MaxH(float want) { return std::min(want, std::floor((g.work.bottom - g.work.top) / g.scale * .82f - 2 * gap::m)); }
float LiteBarSmallW() { return MaxW(g.set.compact ? 580.f : 640.f); }
float LiteBarBigW() { return MaxW(g.set.compact ? 680.f : 760.f); }
float LiteBarBigH() { return MaxH(g.set.compact ? 460.f : 520.f); }

float LiteCurrentW() { return Visible() == Find ? LiteBarBigW() : LiteBarSmallW(); }

float LiteCurrentH() {
  const float fh = FieldH();
  if (Visible() == Find) return LiteBarBigH();
  if (v.expanded && v.homeList.height > 0) {
    const float body = std::min(v.homeList.height, LiteBarBigH() - fh - 15.f);
    return fh + 1.f + 6.f + body + 8.f;
  }
  return fh;
}

void OpenShelfFolder(size_t pinIdx) {
  if (pinIdx >= g.set.pins.size()) return;
  std::vector<MenuItem> items;
  for (auto const& target : g.set.pins[pinIdx].apps) {
    if (const int i = AppIndex(target); i >= 0) {
      auto const& app = g.apps[i];
      items.push_back({nullptr, app.icon, app.name, [n = app.name, t = app.target] { Open(n, t); }});
    }
  }
  if (!items.empty()) OpenMenu(std::move(items), g.ring);
}

void UpdateShelfScroll(int focusIdx) {
  if (!v.shelfRow || v.items.empty()) return;
  const int count = int(v.items.size());
  const int maxFirst = std::max(0, count - v.visibleCols);
  if (focusIdx >= 0 && focusIdx < count) {
    if (focusIdx < v.shelfFirstCol) v.shelfFirstCol = focusIdx;
    else if (focusIdx >= v.shelfFirstCol + v.visibleCols) v.shelfFirstCol = focusIdx - v.visibleCols + 1;
  }
  v.shelfFirstCol = std::clamp(v.shelfFirstCol, 0, maxFirst);
  const float scrollX = float(v.shelfFirstCol) * (kTileW + kTileGap);
  Animate(v.shelfRow, L"Offset", std::nullopt, Snap(-scrollX, 0), kEnter);
  const float top = FieldH() + 1 + std::floor((ShelfH() - kTileH) / 2);
  for (size_t i = 0; i < v.shelfCount && v.shelfFirst + i < g.hots.size(); ++i) {
    const int idx = int(i);
    const float x = v.shelfX + float(idx - v.shelfFirstCol) * (kTileW + kTileGap);
    Hot& h = g.hots[v.shelfFirst + i];
    h.r = {x, top, x + kTileW, top + kTileH};
    h.off = idx < v.shelfFirstCol || idx >= v.shelfFirstCol + v.visibleCols;
  }
}

void PlaceChrome(float w, bool slide) {
  const float fh = FieldH();
  if (Lite()) {
    const float btnSz = 36.f, my = (fh - btnSz) / 2;
    const float pwrX = w - 10.f - btnSz;
    const float gearX = pwrX - 4.f - btnSz;
    ResizeField({gap::xs, 0, gearX - 4.f, fh});
    auto moveBtn = [&](size_t idx, float x) {
      if (idx >= g.hots.size()) return;
      Hot& h = g.hots[idx];
      h.r = {x, my, x + btnSz, my + btnSz};
      if (h.v) slide ? Animate(h.v, L"Offset", std::nullopt, Snap(x, my), kMove) : SetNow(h.v, L"Offset", Snap(x, my));
    };
    moveBtn(v.gearHot, gearX);
    moveBtn(v.powerHot, pwrX);
    if (v.divider) {
      v.divider.Size({w, 1});
      v.divider.IsVisible(H > fh + 2.f);
    }
    return;
  }
  ResizeField({gap::s, 0, w - gap::m - 40, fh});
  if (v.moreHot < g.hots.size()) {
    Hot& more = g.hots[v.moreHot];
    const float mx = w - gap::m - 36, my = (fh - 36) / 2;
    more.r = {mx, my, mx + 36, my + 36};
    if (more.v) slide ? Animate(more.v, L"Offset", std::nullopt, Snap(mx, my), kMove) : SetNow(more.v, L"Offset", Snap(mx, my));
  }
  if (v.divider) v.divider.Size({w, 1});
}

void FillBarLite(bool slide) {
  if (!v.homeList.clip) return;
  std::vector<Row> rows;
  std::vector<std::wstring> seen;
  for (size_t p = 0; p < g.set.pins.size(); ++p) {
    Pin const& pin = g.set.pins[p];
    std::vector<int> found;
    for (auto const& t : pin.apps)
      if (const int i = AppIndex(t); i >= 0) found.push_back(i);
    if (found.empty()) continue;
    if (!pin.folder.empty()) {
      Row r = TextRow({g.apps[found[0]].icon, L"\xE8B7", pin.folder, {}, L"Folder", 0, 0, 0, L"\xE76C"});
      r.key = L"bfold\n" + pin.apps.front();
      r.act = [p] { OpenShelfFolder(p); };
      r.menu = [p] {
        auto change = [p](auto edit) { return [p, edit] { edit(g.set.pins, p), PinsChanged(); }; };
        OpenMenu({{L"\xE8B7", {}, L"Open folder", [p] { OpenShelfFolder(p); }},
                  {L"\xE8AC", {}, L"Rename", [p] { StartRename(p); }},
                  {L"\xE8C6", {}, L"Ungroup", change([](auto& pins, size_t at) { Ungroup(pins, at); })}});
      };
      rows.push_back(std::move(r));
      for (int idx : found) seen.push_back(g.apps[idx].target);
    } else {
      Entry const& e = g.apps[found[0]];
      seen.push_back(e.target);
      Row r = TextRow({e.icon, nullptr, e.name, {}, L"Pinned"});
      r.key = L"bpin\n" + e.target;
      r.act = [n = e.name, t = e.target] { Open(n, t); };
      r.menu = [n = e.name, t = e.target] { AppMenu(n, t); };
      rows.push_back(std::move(r));
    }
  }
  if (g.set.recent) {
    for (auto const& e : RecentItems(6)) {
      if (std::ranges::find(seen, e.target) != seen.end()) continue;
      seen.push_back(e.target);
      const bool isFile = !e.target.starts_with(L"shell:AppsFolder\\");
      Row r = TextRow({e.icon, isFile ? L"\xE8A5" : nullptr, e.name, {}, isFile ? L"Recent" : L"App"});
      r.key = L"brec\n" + e.target;
      r.act = [n = e.name, t = e.target, isFile] {
        if (isFile) Do({Kind::File, n, {}, t}, Act::Open);
        else Open(n, t);
      };
      r.menu = [n = e.name, t = e.target, isFile] {
        if (isFile) {
          OpenMenu({{L"\xE8A7", {}, L"Open", [n, t] { Do({Kind::File, n, {}, t}, Act::Open); }},
                    {L"\xE838", {}, L"Open file location", [n, t] { Do({Kind::File, n, {}, t}, Act::Location); }},
                    {L"\xE8C8", {}, L"Copy path", [t] { CopyClipboardText(t); }, nullptr, {}, true}});
        } else {
          AppMenu(n, t);
        }
      };
      rows.push_back(std::move(r));
    }
  }
  v.homeList.Set(std::move(rows), slide);
  if (v.homeList.clip) v.homeList.clip.IsVisible(v.expanded);
}
}  // namespace

float2 BarSize() {
  if (Lite()) return {LiteCurrentW(), LiteCurrentH()};
  const bool big = Visible() == Find || v.expanded;
  return {MaxW(big ? kBigW : kSmallW), MaxH(big ? kBigH : SmallH())};
}

void DropBarView() { v = {}; }

void FillBar(bool slide) {
  if (Lite()) return FillBarLite(slide);
  if (!v.shelfClip) return;
  v.shelfRow = g.comp.CreateContainerVisual();
  v.shelfClip.Children().RemoveAll();
  v.shelfClip.Children().InsertAtTop(v.shelfRow);
  for (size_t i = v.shelfFirst; i < v.shelfFirst + v.shelfCount && i < g.hots.size(); ++i) g.hots[i].off = true;
  v.items.clear();
  v.shelfFirstCol = 0;
  v.shelfSel = -1;

  std::vector<std::wstring> seen;
  for (size_t p = 0; p < g.set.pins.size(); ++p) {
    Pin const& pin = g.set.pins[p];
    std::vector<int> found;
    for (auto const& t : pin.apps)
      if (const int i = AppIndex(t); i >= 0) found.push_back(i);
    if (found.empty()) continue;
    if (!pin.folder.empty()) {
      v.items.push_back({pin.folder, pin.apps.front(), g.apps[found[0]].icon, true, p, false});
      for (int idx : found) seen.push_back(g.apps[idx].target);
    } else {
      Entry const& e = g.apps[found[0]];
      seen.push_back(e.target);
      v.items.push_back({e.name, e.target, e.icon, false, p, false});
    }
  }
  if (g.set.recent) {
    for (auto const& e : RecentItems(10)) {
      if (std::ranges::find(seen, e.target) != seen.end()) continue;
      seen.push_back(e.target);
      v.items.push_back({e.name, e.target, e.icon, false, 0, !e.target.starts_with(L"shell:AppsFolder\\")});
    }
  }

  const float sh = ShelfH(), top = std::floor((sh - kTileH) / 2);
  if (v.items.empty()) {
    Place(v.shelfRow, Paint(v.shelfW, sh, [sh](DC* dc) {
            Text(dc, L"Type to search apps, settings, and files", Type::Caption, {0, 0, v.shelfW, sh}, look.c.text2, Align::Center);
          }), 0, 0);
    v.shelfFirst = g.hots.size(), v.shelfCount = 0;
    return;
  }

  v.shelfFirst = g.hots.size();
  v.shelfCount = v.items.size();
  for (size_t i = 0; i < v.items.size(); ++i) {
    ShelfItem const& it = v.items[i];
    const float x = float(i) * (kTileW + kTileGap);
    const auto tile = Paint(kTileW, kTileH, [it](DC* dc) {
      const float ix = (kTileW - 32) / 2, iy = 10;
      if (it.isFolder) {
        Fill(dc, {ix - 4, iy - 4, ix + 36, iy + 36}, kPanelRadius, look.c.card);
        Outline(dc, {ix - 4, iy - 4, ix + 36, iy + 36}, kPanelRadius, look.c.cardStroke);
        if (it.icon) Image(dc, it.icon.get(), {ix + 4, iy + 4, ix + 28, iy + 28});
        else Glyph(dc, L"\xE8B7", 20, {ix, iy, ix + 32, iy + 32}, look.c.text);
      } else if (it.icon) {
        Image(dc, it.icon.get(), {ix, iy, ix + 32, iy + 32});
      } else {
        Glyph(dc, it.isFile ? L"\xE8A5" : L"\xE71D", 24, {ix, iy, ix + 32, iy + 32}, look.c.text);
      }
      Text(dc, it.name, Type::Caption, {4, 48, kTileW - 4, kTileH - 4}, look.c.text, Align::Center);
    });
    Place(v.shelfRow, tile, x, top);
    if (slide) Animate(tile, L"Opacity", 0.f, 1.f, kFade);
    const float panelY = FieldH() + 1 + top;
    Hot& hot = AddHot({v.shelfX + x, panelY, v.shelfX + x + kTileW, panelY + kTileH}, it.name, kHome, 1, [it] {
      if (it.isFolder) OpenShelfFolder(it.pinIdx);
      else if (it.isFile) Do({Kind::File, it.name, {}, it.target}, Act::Open);
      else Open(it.name, it.target);
    });
    hot.tooltip = it.name;
    hot.menu = [it] {
      if (it.isFolder) {
        auto change = [p = it.pinIdx](auto edit) { return [p, edit] { edit(g.set.pins, p), PinsChanged(); }; };
        OpenMenu({{L"\xE8B7", {}, L"Open folder", [p = it.pinIdx] { OpenShelfFolder(p); }},
                  {L"\xE8AC", {}, L"Rename", [p = it.pinIdx] { StartRename(p); }},
                  {L"\xE8C6", {}, L"Ungroup", change([](auto& pins, size_t at) { Ungroup(pins, at); })}});
      } else if (it.isFile) {
        OpenMenu({{L"\xE8A7", {}, L"Open", [it] { Do({Kind::File, it.name, {}, it.target}, Act::Open); }},
                  {L"\xE838", {}, L"Open file location", [it] { Do({Kind::File, it.name, {}, it.target}, Act::Location); }},
                  {L"\xE8C8", {}, L"Copy path", [t = it.target] { CopyClipboardText(t); }, nullptr, {}, true}});
      } else {
        AppMenu(it.name, it.target);
      }
    };
  }
  UpdateShelfScroll(-1);
}

void BarSearchHeight(float contentH) {
  if (!Bar() || !Lite()) return;
  v.liteSearchH = contentH;
  BarPage();
}

void BarPage() {
  if (Lite()) {
    if (!v.divider) return;
    if (Visible() == Find) {
      v.expanded = false;
      if (v.homeList.clip) v.homeList.clip.IsVisible(false);
    }
    const float tw = LiteCurrentW(), th = LiteCurrentH();
    const bool slide = g.shown && !g.dirty;
    if (tw != W || th != H) SizePanel(tw, th, slide);
    PlaceChrome(tw, slide);
    return;
  }
  if (!v.shelfClip) return;
  if (Visible() == Find) v.expanded = false;
  const bool big = Visible() == Find || v.expanded;
  const float tw = MaxW(big ? kBigW : kSmallW), th = MaxH(big ? kBigH : SmallH());
  if (tw == W && th == H) return;
  const bool slide = g.shown && !g.dirty;
  SizePanel(tw, th, slide);
  PlaceChrome(tw, slide);
}

bool BarHomeKey(UINT vk) {
  if (!Bar() || Visible() != Home || g.renaming >= 0) return false;
  if (Lite()) {
    if (vk == VK_ESCAPE && v.expanded) {
      v.expanded = false;
      if (v.homeList.clip) v.homeList.clip.IsVisible(false);
      SetOver({});
      BarPage();
      return true;
    }
    if (vk == VK_DOWN && !v.expanded && !v.homeList.rows.empty()) {
      v.expanded = true;
      if (v.homeList.clip) v.homeList.clip.IsVisible(true);
      BarPage();
      const int first = v.homeList.Next(-1, 1);
      if (first >= 0) v.homeList.Select(first, false), SetOver({&v.homeList, first}, true);
      return true;
    }
    return false;
  }
  if (vk == VK_DOWN) {
    if (!v.expanded) {
      v.expanded = true;
      SetView(View::Files);
      return true;
    }
    return false;
  }
  if ((vk == VK_LEFT || vk == VK_RIGHT) && v.shelfCount > 0) {
    const int dir = vk == VK_RIGHT ? 1 : -1;
    int next = v.shelfSel < 0 ? (dir > 0 ? 0 : int(v.shelfCount) - 1) : std::clamp(v.shelfSel + dir, 0, int(v.shelfCount) - 1);
    v.shelfSel = next;
    UpdateShelfScroll(next);
    SetOver({nullptr, int(v.shelfFirst + size_t(next))}, true);
    return true;
  }
  if (vk == VK_HOME && v.shelfCount > 0) {
    v.shelfSel = 0;
    UpdateShelfScroll(0);
    SetOver({nullptr, int(v.shelfFirst)}, true);
    return true;
  }
  if (vk == VK_END && v.shelfCount > 0) {
    v.shelfSel = int(v.shelfCount) - 1;
    UpdateShelfScroll(v.shelfSel);
    SetOver({nullptr, int(v.shelfFirst + size_t(v.shelfSel))}, true);
    return true;
  }
  return false;
}

void BuildBar() {
  const float fh = FieldH();
  if (Lite()) {
    const float w = LiteCurrentW(), smallW = LiteBarSmallW(), bigW = LiteBarBigW(), bigH = LiteBarBigH();
    const float btnSz = 36.f, my = (fh - btnSz) / 2;
    const float pwrX = w - 10.f - btnSz;
    const float gearX = pwrX - 4.f - btnSz;
    BuildField(g.panel, {gap::xs, 0, gearX - 4.f, fh}, 0, false);

    v.gearHot = g.hots.size();
    Hot& gear = IconButton(g.panel, {gearX, my, gearX + btnSz, my + btnSz}, L"\xE713", L"Settings", kEvery, 9, [] { OpenHub(); });
    gear.radius = btnSz / 2;
    gear.tooltip = L"Settings";
    v.powerHot = g.hots.size();
    Hot& pwr = IconButton(g.panel, {pwrX, my, pwrX + btnSz, my + btnSz}, L"\xE7E8", L"Power", kEvery, 9, [] { PowerMenu(); });
    pwr.radius = btnSz / 2;
    pwr.tooltip = L"Power";

    v.divider = g.comp.CreateSpriteVisual();
    v.divider.Size({w, 1});
    v.divider.Brush(g.comp.CreateColorBrush(WinColor(look.c.divider)));
    v.divider.IsVisible(H > fh + 2.f);
    Place(g.panel, v.divider, 0, fh);

    const float listTop = fh + 1.f + 6.f;
    v.homeList.Build(g.pages[Home], {gap::s, listTop, smallW - gap::s, bigH - 8.f}, Home, 1);
    v.homeList.clip.IsVisible(v.expanded);
    // Two-column search (Lite left list + Windows 11 Details pane) built for the expanded Bar Lite size
    BuildSearch(g.pages[Find], {gap::m, fh + 1.f + gap::s, bigW - gap::m, bigH - gap::m});
    FillBar();
    return;
  }

  const float sh = ShelfH();
  const float bigW = MaxW(kBigW), bigH = MaxH(kBigH);
  BuildField(g.panel, {gap::s, 0, W - gap::m - 40, fh}, 0, false);
  v.moreHot = g.hots.size();
  const float mx = W - gap::m - 36, my = (fh - 36) / 2;
  Hot& more = IconButton(g.panel, {mx, my, mx + 36, my + 36}, L"\xE712", L"More options", kEvery, 9, [] { BarMoreMenu(); });
  more.tooltip = L"More options";

  v.divider = g.comp.CreateSpriteVisual();
  v.divider.Size({W, 1});
  v.divider.Brush(g.comp.CreateColorBrush(WinColor(look.c.divider)));
  Place(g.panel, v.divider, 0, fh);

  const float smallW = MaxW(kSmallW);
  const float availW = std::max(kTileW, smallW - 2 * gap::l);
  v.visibleCols = std::max(1, int((availW + kTileGap) / (kTileW + kTileGap)));
  v.shelfW = float(v.visibleCols) * kTileW + float(v.visibleCols - 1) * kTileGap;
  v.shelfX = std::floor((smallW - v.shelfW) / 2);

  v.shelfClip = g.comp.CreateContainerVisual();
  v.shelfClip.Size({v.shelfW, sh});
  v.shelfClip.Clip(g.comp.CreateInsetClip());
  Place(g.pages[Home], v.shelfClip, v.shelfX, fh + 1);

  // Build search view for the expanded 760x560 geometry so it fills cleanly when grown
  BuildSearch(g.pages[Find], {gap::l, fh + 1 + gap::s, bigW - gap::l, bigH - gap::l});
  FillBar();
}
