// The Bar layout: a search box in the middle of the screen with the pinned and recent apps under it; it grows for the results.
#include "ui.h"

static struct {
  List list;
} v;

static float FieldH() { return std::round(56 * textScale); }
static float Tallest() { return std::min(520.f, (g.work.bottom - g.work.top) / g.scale * .82f - 2 * gap::m); }  // it starts 18% down

float2 BarSize() { return {680, Tallest()}; }

void DropBarView() { v = {}; }

void FillBar(bool slide) {
  std::vector<Row> rows;
  std::vector<std::wstring> shown;
  auto add = [&](Entry const& e, std::wstring_view section) {
    if (std::ranges::find(shown, e.target) != shown.end()) return;
    shown.push_back(e.target);
    Row r = TextRow({e.icon, L"\xE8A5", e.name, {}, e.when});
    r.key.insert(0, section);
    r.act = [n = e.name, t = e.target] { Open(n, t); };
    r.menu = [n = e.name, t = e.target] { AppMenu(n, t); };
    rows.push_back(std::move(r));
  };
  for (auto& pin : g.set.pins)
    for (auto& target : pin.apps)
      if (const int i = AppIndex(target); i >= 0) {
        if (rows.empty()) rows.push_back(Heading(L"Pinned"));
        add(g.apps[i], L"pin");
      }
  if (g.set.recent) {
    const size_t pinned = rows.size();
    for (auto& e : RecentItems(6)) add(e, L"recent");
    if (rows.size() > pinned) rows.insert(rows.begin() + pinned, Heading(L"Recent"));
  }
  v.list.Set(std::move(rows), slide);
  if (g.at == Home) BarPage();
}

void BarPage() {
  if (!v.list.clip) return;
  const float chrome = FieldH() + 1 + FooterH() + 2 * gap::xs, most = Tallest();
  const float h = std::round(Visible() == Find ? most : std::clamp(v.list.height + chrome, chrome + RowH(), most));
  if (h == H) return;
  const bool slide = g.shown && !g.dirty;
  SizePanel(h, slide);
  MoveFooter(slide);
}

void BuildBar() {
  const float top = FieldH() + 1 + gap::xs, bottom = H - FooterH() - gap::xs;
  BuildField(g.panel, {gap::s, 0, W - gap::s, FieldH()}, 0, false);
  Place(g.panel, Paint(W, 1, [](DC* dc) { Fill(dc, {0, 0, W, 1}, 0, look.c.divider); }), 0, FieldH());
  v.list.Build(g.pages[Home], {gap::xs, top, W - gap::xs, bottom}, Home, 1);
  BuildSearch(g.pages[Find], {gap::xs, top, W - gap::xs, bottom});
  BuildFooter();
  FillBar();
}
