// The search view both layouts share: filters, results, what each result can do, and the file search and end process views.
#include "ui.h"

static struct {
  D2D1_RECT_F area{};
  Tabs tabs;
  List list;
  wuc::SpriteVisual preview{nullptr};  // file search: the selected file, at the right
  D2D1_RECT_F previewRect{};
  std::unique_ptr<FilePreview> file;
  std::wstring filePath;
  unsigned fileGen = 0;
} v;

static float TabsH() { return std::round(40 * textScale); }

void DropSearch() {
  const unsigned gen = v.fileGen;  // a preview still on its way must not match a new one
  v = {};
  v.fileGen = gen;
}

wchar_t const* SearchPrompt() {
  if (g.view == View::Files) return L"Search files and folders";
  if (g.view == View::Processes) return L"Search running apps and processes";
  return Bar() ? L"Search apps, files, settings, and commands" : L"Search for apps, settings, and files";
}

// ---- what a result can do

static MenuItem Copy(wchar_t const* label, std::wstring text, Key key = {'C', true, true}, bool line = false) {
  return {L"\xE8C8", {}, label, [text = std::move(text)] { CopyClipboardText(text) ? Say(L"Copied") : Say(L"Another program is using the clipboard", true); }, nullptr, key, line};
}

std::vector<MenuItem> ResultActions(Result const& r) {
  constexpr Key enter{VK_RETURN}, locate{'E', true};
  const std::wstring t = r.target;
  auto run = [&](wchar_t const* glyph, wchar_t const* label, Act act = Act::Open, Key key = {}, bool line = false, bool danger = false) {
    return MenuItem{glyph, {}, label, [r, act] { Do(r, act); }, nullptr, key, line, danger};
  };
  switch (r.kind) {    case Kind::App: {
      std::vector<MenuItem> out{run(L"\xE8E5", L"Open", Act::Open, enter)};
      if (!IsPackaged(t)) out.push_back(run(L"\xE7EF", L"Run as administrator", Act::Admin, {VK_RETURN, true, true}));
      out.push_back(run(L"\xE838", L"Open file location", Act::Location, locate));
      const bool pinned = Pinned(t);
      out.push_back({pinned ? L"\xE77A" : L"\xE718", {}, pinned ? L"Unpin from Start" : L"Pin to Start", [t, pinned] {
                       if (pinned) Unpin(g.set.pins, t);
                       else g.set.pins.push_back({L"", {t}});
                       PinsChanged();
                       Say(pinned ? L"Unpinned" : L"Pinned");
                     }, nullptr, {'P', true}, true});
      return out;
    }
    case Kind::File:
      return {run(L"\xE8E5", L"Open", Act::Open, enter),
              run(L"\xE838", L"Open file location", Act::Location, locate),
              run(L"\xE756", L"Open in Terminal", Act::Terminal),
              Copy(L"Copy path", t, {'C', true, true}, true),
              Copy(L"Copy name", r.name, {'C', true}),
              run(L"\xE74D", L"Delete", Act::Recycle, {VK_DELETE, true}, true, true)};
    case Kind::Calc:
      return {run(L"\xE8C8", L"Copy answer", Act::Open, enter), Copy(L"Copy calculation", std::wstring(ParsePrefix(g.query).body))};
    case Kind::Run:
      return {run(L"\xE756", L"Run", Act::Open, enter), Copy(L"Copy command", t)};
    case Kind::Process: {
      std::vector<MenuItem> out{run(L"\xE711", L"End process", Act::Open, enter, false, true)};
      for (auto const& p : g.procs)
        if (std::to_wstring(p.pid) == t && !p.path.empty())
          out.push_back({L"\xE838", {}, L"Open file location", [n = p.name, path = p.path] { Do({Kind::File, n, {}, path}, Act::Location); }, nullptr, locate});
      out.push_back(Copy(L"Copy name", r.name, {'C', true}, true));
      out.push_back(Copy(L"Copy process ID", t));
      return out;
    }
    case Kind::Command:
      return {run(L"\xE756", L"Run", Act::Open, enter)};
    case Kind::Window:
      return {run(L"\xE737", L"Switch to", Act::Open, enter)};
    case Kind::Prefix:
      return {{L"\xE721", {}, L"Use", [t] {
                 SetWindowTextW(g.edit, t.c_str());
                 SendMessageW(g.edit, EM_SETSEL, t.size(), t.size());
               }, nullptr, enter}};
    case Kind::Web:
      return {run(L"\xE774", L"Search the web", Act::Open, enter)};
    default:
      return {run(L"\xE8E5", L"Open", Act::Open, enter)};
  }
}

static Result const* Selected() { return size_t(v.list.sel) < g.results.size() ? &g.results[v.list.sel] : nullptr; }

void RunSelected() {
  if (Result const* r = Selected()) ResultActions(*r).front().act();
}

void SelectedMenu() {
  Result const* r = Selected();
  if (!r) return;
  g.anchor = RectOf(g.over && !g.over.list ? g.over : Focus{&v.list, v.list.sel});  // the button that was pressed, or the row
  OpenMenu(ResultActions(*r));
}

bool SearchKey(UINT vk, bool ctrl, bool shift) {
  List& list = v.list;
  if (vk == VK_UP || vk == VK_DOWN || vk == VK_PRIOR || vk == VK_NEXT) {
    const int dir = vk == VK_DOWN || vk == VK_NEXT ? 1 : -1;
    int to = list.sel;
    for (int steps = vk == VK_UP || vk == VK_DOWN ? 1 : std::max(1, int(list.ViewH() / RowH()) - 1); steps > 0; --steps) to = list.Next(to, dir);
    list.Select(to);
    list.Show(to);
    if (g.view == View::Files) UpdateResults();
    return true;
  }
  Result const* r = Selected();
  if (!r) return false;
  if (vk == 'K' && ctrl) return SetOver({}), SelectedMenu(), true;
  g.anchor = RectOf({&list, list.sel});  // for a question
  if (vk == 'C' && !shift) {  // copies the selected text of the search box first
    DWORD a = 0, b = 0;
    SendMessageW(g.edit, EM_GETSEL, WPARAM(&a), LPARAM(&b));
    if (a != b) return false;
  }
  for (auto& item : ResultActions(*r))
    if (item.key.vk == vk && item.key.ctrl == ctrl && item.key.shift == shift) return item.act(), true;
  return false;
}

// ---- finding

static std::wstring ShortFolder(std::wstring_view path) {  // "Documents › Projects"
  const size_t slash = path.find_last_of(L"\\/");
  if (slash == path.npos || slash == 0) return L"";
  std::wstring_view dir = path.substr(0, slash);
  const size_t prev = dir.find_last_of(L"\\/");
  if (prev == dir.npos) return std::wstring(dir);
  const std::wstring leaf(dir.substr(prev + 1));
  const size_t prev2 = prev > 0 ? dir.rfind(L'\\', prev - 1) : dir.npos;
  const std::wstring parent(prev2 == dir.npos ? dir.substr(0, prev) : dir.substr(prev2 + 1, prev - prev2 - 1));
  if (parent.empty() || parent.ends_with(L':') || !_wcsicmp(parent.c_str(), L"Users")) return leaf;
  return parent + L" \x203A " + leaf;
}

struct Section {
  std::wstring title;
  std::vector<Result> results;
};

static std::vector<Section> FindProcesses() {
  std::vector<Section> out;
  for (auto& r : SearchProcesses(g.procs, g.query)) {
    if (r.kind == Kind::Section) out.push_back({r.name});
    else if (!out.empty()) out.back().results.push_back(std::move(r));
  }
  return out;
}
static std::vector<Section> FindFiles() {
  if (g.query.empty()) return {{L"Recent files", g.recentFiles}};
  Section files{L"Files", g.files};
  for (auto& f : files.results) {
    const int m = MatchQuery(f.name, g.query, &f.hit);
    f.hitLen = m == 0 || m == 1 ? g.query.size() : 0;
  }
  return {std::move(files)};
}

static std::vector<Section> FindAll() {
  const ParsedQuery pq = ParsePrefix(g.query);
  auto found = Search(g.query, g.chip, g.apps, g.files, g.set.used, g.set.settings, g.tasks, g.windows);
  if (pq.prefix != Prefix::None) return {{L"Results", std::move(found)}};
  Section calc{L"Calculator"}, best{L"Results"}, files{L"Files"}, web{L"Web"};
  for (auto& r : found) (r.kind == Kind::Calc ? calc : r.kind == Kind::File ? files : r.kind == Kind::Web ? web : best).results.push_back(std::move(r));  if (g.chip == ChipAll && files.results.size() > 5) files.results.resize(5);
  return {std::move(calc), std::move(best), std::move(files), std::move(web)};
}

static wchar_t const* KindGlyph(Kind k) {
  switch (k) {
    case Kind::Calc: return L"\xE8EF";
    case Kind::App: return L"\xE71D";
    case Kind::Setting: return L"\xE713";
    case Kind::File: return L"\xE8A5";
    case Kind::Web: return L"\xE774";
    case Kind::Power: return L"\xE7E8";
    case Kind::Prefix: return L"\xE721";
    case Kind::Window: return L"\xE737";
    default: return L"\xE756";
  }
}

static wchar_t const* KindName(Kind k) {
  switch (k) {
    case Kind::App: return L"App";
    case Kind::Setting: return L"Setting";
    case Kind::File: return L"File";
    case Kind::Command: return L"Command";
    case Kind::Window: return L"Open window";
    default: return L"";
  }
}

static Row ResultRow(Result const& r) {
  if (r.kind == Kind::Calc) {
    Row row;
    row.name = r.name, row.role = ROLE_SYSTEM_LISTITEM;
    row.h = std::round(56 * textScale);
    row.key = L"calc" + g.query + r.name;
    row.paint = [name = r.name, h = row.h](DC* dc, float w) { Text(dc, name, Type::Title, {gap::l, 0, w - gap::l, h}, look.c.text); };
    return row;
  }
  std::wstring detail = r.kind == Kind::File ? ShortFolder(r.target) : r.sub, end = r.badge.empty() ? KindName(r.kind) : r.badge;
  if (r.kind == Kind::App || detail == r.name || detail == L"Settings") detail.clear();
  Row row = TextRow({r.icon, r.glyph ? r.glyph : KindGlyph(r.kind), r.name, std::move(detail), std::move(end), r.hit, r.hitLen});
  row.key += std::format(L"\n{} {}", int(r.kind), r.target);
  return row;
}

static void PaintPreview() {
  if (!v.preview) return;
  Repaint(v.preview, [](DC* dc) {
    const float w = v.previewRect.right - v.previewRect.left, h = v.previewRect.bottom - v.previewRect.top, x = gap::l;
    Fill(dc, {0, gap::s, 1, h - gap::s}, 0, look.c.divider);
    if (!v.file) return Text(dc, v.filePath.empty() ? L"Select a file to preview it" : L"", Type::Body, {x, 0, w - x, h}, look.c.text2, Align::Center);
    FilePreview const& p = *v.file;
    const D2D1_RECT_F box{x, gap::s, w - gap::s, std::floor(h * .5f)};
    Fill(dc, box, kRadius, look.c.card);
    const float cx = (box.left + box.right) / 2, cy = (box.top + box.bottom) / 2;
    if (p.isImage && p.thumb) ImageContain(dc, p.thumb.get(), Grow(box, -gap::s));
    else if (p.isText && !p.textSnippet.empty()) TextWrap(dc, p.textSnippet, Type::Mono, Grow(box, -gap::m), look.c.text);
    else if (p.icon) Image(dc, p.icon.get(), {cx - 24, cy - 24, cx + 24, cy + 24});
    else Glyph(dc, p.isDir ? L"\xE8B7" : L"\xE8A5", 48, box, look.c.text2);
    float y = box.bottom + gap::m;
    const float line = 24 * textScale;
    Text(dc, p.name, Type::Strong, {x, y, w - gap::s, y + line}, look.c.text);
    for (auto const& [label, value] : {std::pair{L"Type", &p.type}, {L"Size", &p.sizeText}, {L"Modified", &p.modifiedText}, {L"Folder", &p.folder}}) {
      if (value->empty() || (y += line) + line > h) continue;
      Text(dc, label, Type::Caption, {x, y, x + 64 * textScale, y + line}, look.c.text2);
      Text(dc, *value, Type::Caption, {x + 64 * textScale, y, w - gap::s, y + line}, look.c.text);
    }
  });
}

static void UpdatePreview() {
  const bool on = g.view == View::Files;
  if (v.preview) v.preview.IsVisible(on);
  if (!on) return void((v.file.reset(), v.filePath.clear()));
  Result const* r = Selected();
  const std::wstring path = r && r->kind == Kind::File ? r->target : L"";
  if (path == v.filePath && v.preview) return;
  v.filePath = path;
  if (path.empty()) v.file.reset();
  if (!v.preview) {
    v.preview = Paint(v.previewRect.right - v.previewRect.left, v.previewRect.bottom - v.previewRect.top, [](DC*) {});
    Place(g.pages[Find], v.preview, v.previewRect.left, v.previewRect.top);
  }
  if (!v.file) PaintPreview();  // else the old one stays until the new one is ready
  if (!path.empty()) RequestFilePreview(g.hwnd, WM_APP_PREVIEW, path, ++v.fileGen, g.iconPx);
}

void ShowPreview(std::unique_ptr<FilePreview> p, unsigned gen) {
  if (gen != v.fileGen || g.view != View::Files) return;
  v.file = std::move(p);
  PaintPreview();
}

void UpdateResults() {
  TurnPage();
  if (Visible() != Find || !v.list.clip) return;
  const bool files = g.view == View::Files;
  const float right = files ? std::floor((v.area.left + v.area.right) / 2) : v.area.right;  // half the width beside a preview
  const float top = v.area.top + (g.view == View::Root ? TabsH() : gap::xs);
  if (v.list.view.right != right || v.list.view.top != top) {
    v.tabs.Show(g.view == View::Root);
    v.list.Set({});
    v.list.view.top = top, v.list.view.right = right;
    v.list.clip.Offset(Snap(v.area.left, top));
    v.list.clip.Size({v.list.ViewW(), v.list.ViewH()});
  }
  g.results.clear();
  std::vector<Row> rows;
  for (auto& s : g.view == View::Processes ? FindProcesses() : files ? FindFiles() : FindAll()) {
    if (s.results.empty()) continue;
    rows.push_back(Heading(s.title));
    g.results.push_back({Kind::Section, s.title});
    for (auto& r : s.results) {
      Row row = ResultRow(r);
      row.act = [r] { ResultActions(r).front().act(); };
      row.menu = [r] { OpenMenu(ResultActions(r)); };
      rows.push_back(std::move(row));
      g.results.push_back(std::move(r));
    }
  }
  if (rows.empty()) {
    rows.push_back(Heading(g.procsLoading ? L"Loading" : g.query.empty() ? L"Type to search" : L"No results for \"" + g.query + L"\""));
    g.results.push_back({Kind::Section, rows[0].name});
  }
  v.list.Set(std::move(rows));
  if (v.list.sel < 0) v.list.Select(v.list.rows.size() > 1 ? v.list.Next(-1, 1) : -1, false);
  UpdatePreview();
}

void AskFiles() {
  ++g.gen;
  const bool more = g.view == View::Files || g.chip == ChipFiles, want = g.view == View::Files || (g.view == View::Root && g.set.files);
  FileSearch(g.hwnd, WM_APP_FILES, want ? g.query : L"", g.gen, g.iconPx, more ? 40 : 6);
}

void OnQuery() {  // EN_CHANGE from the edit control
  std::wstring q(GetWindowTextLengthW(g.edit), L'\0');
  GetWindowTextW(g.edit, q.data(), int(q.size()) + 1);
  if (g.renaming >= 0) return g.rename = std::move(q), UpdateField();
  if (q == g.query) return;
  g.query = std::move(q);
  CloseMenu();
  SetOver({});
  if (v.list.clip) v.list.Select(-1), v.list.Scroll(0, false);
  const std::wstring_view body = ParsePrefix(g.query).body;
  std::erase_if(g.files, [&](Result const& f) { return body.empty() || !NameMatches(f.name, body); });
  AskFiles();
  UpdateResults();
  UpdateField();
}

void SetChip(int chip) {
  g.chip = Chip((chip + 4) % 4);
  v.tabs.Set(g.chip);
  AskFiles();
  if (v.list.clip) v.list.Select(-1), v.list.Scroll(0, false);
  UpdateResults();
}

void SetView(View view) {
  CloseMenu();
  SetOver({});
  g.view = view;
  g.files.clear(), g.recentFiles.clear(), g.procs.clear();
  g.procsLoading = view == View::Processes;
  g.query.clear();
  SetWindowTextW(g.edit, L"");
  if (view == View::Processes)
    Background([px = g.iconPx] {
      auto list = std::make_shared<std::vector<ProcInfo>>(LoadProcesses(px));
      OnUi([list] {
        if (g.view != View::Processes) return;
        g.procs = std::move(*list), g.procsLoading = false;
        UpdateResults();
      });
    });
  if (view == View::Files)
    Background([px = g.iconPx] {
      auto list = std::make_shared<std::vector<Result>>(LoadRecentFiles(20, px));
      OnUi([list] {
        if (g.view != View::Files) return;
        g.recentFiles = std::move(*list);
        UpdateResults();
      });
    });
  AskFiles();
  UpdateResults();
  UpdateField();
}

void BuildSearch(wuc::ContainerVisual const& page, D2D1_RECT_F area) {
  v.area = area;
  v.tabs.Build(page, area.left + gap::xs, area.top, {L"All", L"Apps", L"Files", L"Settings"}, kFind, 2, [](int i) { SetChip(i); });
  v.tabs.Set(g.chip);
  v.list.Build(page, {area.left, area.top + TabsH(), area.right, area.bottom}, Find, 3);
  v.previewRect = {std::floor((area.left + area.right) / 2), area.top + gap::xs, area.right, area.bottom};
}
