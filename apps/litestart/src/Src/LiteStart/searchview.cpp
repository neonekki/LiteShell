// Shared search view for Classic and Bar:
// - Lite style (default): clean single-column list with bold match highlights, right-aligned category,
//   Shift / Enter keycap hints, no bulky Details pane. Bar Lite dynamically sizes to fit results.
// - Windows 11 style: two-column view with 5 tabs, Best Match + grouped sections, and right Details pane.
#include "ui.h"

namespace {
constexpr int kTabCount = 5;

struct ActionSlot {
  size_t hotIdx = 0;
  std::function<void()> act;
};

struct {
  D2D1_RECT_F area{}, detailsRect{};
  Tabs tabs;
  List list;
  // Right details card
  wuc::ContainerVisual details{nullptr};
  wuc::SpriteVisual detailsFace{nullptr};
  std::vector<ActionSlot> actions;
  size_t detailsHotFirst = 0, detailsHotLast = 0;
  // Empty state "Search the web" accent button
  wuc::ContainerVisual emptyBox{nullptr};
  size_t emptyBtnHot = size_t(-1);
  // File preview state
  std::unique_ptr<FilePreview> file;
  std::wstring filePath;
  unsigned fileGen = 0;
  // In-place confirmation state
  std::optional<Result> confirm;
  int lastSel = -2;
  std::wstring lastKey;
} v;

float TabsH() { return std::round(40 * textScale); }

std::wstring MiddleEllipsis(std::wstring_view s, size_t maxChars) {
  if (s.size() <= maxChars || maxChars < 8) return std::wstring(s);
  const size_t head = (maxChars - 1) * 45 / 100;
  const size_t tail = maxChars - 1 - head;
  return std::wstring(s.substr(0, head)) + L"\x2026" + std::wstring(s.substr(s.size() - tail));
}

std::wstring ShortFolder(std::wstring_view path) {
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

wchar_t const* KindGlyph(Kind k) {
  switch (k) {
    case Kind::Calc: return L"\xE8EF";
    case Kind::App: return L"\xE71D";
    case Kind::Setting: return L"\xE713";
    case Kind::File: return L"\xE8A5";
    case Kind::Web: return L"\xE774";
    case Kind::Power: return L"\xE7E8";
    case Kind::Prefix: return L"\xE721";
    case Kind::Window: return L"\xE737";
    case Kind::Process: return L"\xE711";
    default: return L"\xE756";
  }
}

wchar_t const* KindName(Kind k) {
  switch (k) {
    case Kind::App: return L"App";
    case Kind::Setting: return L"Settings";
    case Kind::File: return L"File";
    case Kind::Command: return L"Command";
    case Kind::Window: return L"Open window";
    case Kind::Process: return L"Process";
    case Kind::Power: return L"Power";
    case Kind::Calc: return L"Calculator";
    case Kind::Web: return L"Web";
    case Kind::Run: return L"Command";
    default: return L"";
  }
}

OpenWindow const* FindOpenWindowForApp(std::wstring_view appName) {
  for (auto const& w : g.windows)
    if (w.hwnd && IsWindow(w.hwnd) && !_wcsicmp(w.app.c_str(), std::wstring(appName).c_str())) return &w;
  return nullptr;
}

Entry const* FindAppForWindow(std::wstring_view appName) {
  for (auto const& a : g.apps)
    if (!_wcsicmp(a.name.c_str(), std::wstring(appName).c_str())) return &a;
  return nullptr;
}

bool HasOpenAnother(Result const& r) {
  if (r.kind == Kind::App) return FindOpenWindowForApp(r.name) != nullptr;
  if (r.kind == Kind::Window) return FindAppForWindow(r.sub) != nullptr;
  return false;
}

void DrawKeycap(DC* dc, std::wstring_view label, float rightX, float midY) {
  const float tw = std::ceil(TextWidth(label, Type::Caption));
  const float kw = std::max(24.f, tw + 12.f), kh = std::round(22.f * textScale);
  const D2D1_RECT_F kr{rightX - kw, midY - kh / 2, rightX, midY + kh / 2};
  Fill(dc, kr, 5.f, look.c.card);
  Outline(dc, kr, 5.f, look.c.controlStroke);
  Text(dc, label, Type::Caption, kr, look.c.text, Align::Center);
}

bool LiteShowsTabs() { return Lite() && Classic() && g.view == View::Root; }
bool HasDetailsPane() { return !Lite() || Bar(); }

MenuItem CopyItem(wchar_t const* label, std::wstring text, Key key = {'C', true, false}, bool line = false) {
  return {L"\xE8C8", {}, label, [text = std::move(text)] { CopyClipboardText(text) ? Say(L"Copied") : Say(L"Clipboard busy", true); }, nullptr, key, line};
}

Result const* Selected() { return v.list.sel >= 0 && size_t(v.list.sel) < g.results.size() ? &g.results[v.list.sel] : nullptr; }

void ClearDetailsHots() {
  if (v.detailsHotFirst < v.detailsHotLast && v.detailsHotLast <= g.hots.size()) {
    if (!g.over.list && g.over.i >= int(v.detailsHotFirst) && g.over.i < int(v.detailsHotLast)) g.over = {};
    if (!g.held.list && g.held.i >= int(v.detailsHotFirst) && g.held.i < int(v.detailsHotLast)) g.held = {};
    if (v.detailsHotLast == g.hots.size()) g.hots.resize(v.detailsHotFirst);
    else for (size_t i = v.detailsHotFirst; i < v.detailsHotLast; ++i) g.hots[i].off = true;
  }
  v.detailsHotFirst = v.detailsHotLast = 0;
  v.actions.clear();
  if (v.details) v.details.Children().RemoveAll();
}

void RenderDetails();

void RunConfirmed(Result const& r) {
  v.confirm.reset();
  Run(g.hwnd, WM_APP_DONE, r, Act::Open);
  RenderDetails();
}

void RenderDetails() {
  if (!HasDetailsPane() || !v.details) return;
  ClearDetailsHots();
  const auto dr = v.detailsRect;
  const float w = dr.right - dr.left, h = dr.bottom - dr.top;
  if (w < 120 || h < 120) return;

  // Card background (borderless & rounder in Lite mode)
  const float cardRad = Lite() ? 12.f : kPanelRadius;
  Place(v.details, Paint(w, h, [w, h, cardRad](DC* dc) {
          Fill(dc, {0, 0, w, h}, cardRad, look.c.layer);
          if (!Lite() || look.highContrast) Outline(dc, {0, 0, w, h}, cardRad, look.highContrast ? look.c.text : look.c.cardStroke);
        }), 0, 0);

  Result const* r = Selected();
  if (!r || r->kind == Kind::Section) return;

  const float pad = gap::l;
  const bool confirming = v.confirm.has_value();

  if (confirming) {
    Result const cr = *v.confirm;
    const std::wstring title = cr.kind == Kind::Process ? L"End " + cr.name + L"?" : cr.name + L"?";
    const std::wstring body = cr.kind == Kind::Process
                                  ? L"Unsaved work in this program will be lost."
                                  : L"This deletes every item in the Recycle Bin for good.";
    const std::wstring actLabel = cr.kind == Kind::Process ? L"End process" : L"Empty";
    Place(v.details, Paint(w, h, [&, w, h, pad, title, body, cr](DC* dc) {
            const float cx = w / 2;
            Glyph(dc, cr.glyph ? cr.glyph : KindGlyph(cr.kind), 32, {cx - 24, pad + gap::s, cx + 24, pad + gap::s + 48}, look.c.critical);
            Text(dc, title, Type::Subtitle, {pad, pad + 64, w - pad, pad + 96}, look.c.text, Align::Center);
            TextWrap(dc, body, Type::Body, {pad, pad + 104, w - pad, pad + 168}, look.c.text2);
          }), 0, 0);
    const float btnY = pad + 184, btnH = std::round(36 * textScale), btnW = std::floor((w - 2 * pad - gap::s) / 2);
    v.detailsHotFirst = g.hots.size();
    Hot& go = Button(v.details, {pad, btnY, pad + btnW, btnY + btnH}, actLabel, kFind, 4, [cr] { RunConfirmed(cr); }, false, true);
    go.r = Move(go.r, dr.left, dr.top);
    Hot& cancel = Button(v.details, {pad + btnW + gap::s, btnY, pad + 2 * btnW + gap::s, btnY + btnH}, L"Cancel", kFind, 4, [] { CloseConfirm(); });
    cancel.r = Move(cancel.r, dr.left, dr.top);
    v.detailsHotLast = g.hots.size();
    v.actions.push_back({v.detailsHotFirst, go.act});
    v.actions.push_back({v.detailsHotFirst + 1, cancel.act});
    SetOver({nullptr, int(v.detailsHotFirst + 1)}, true);  // Cancel focused by default
    return;
  }

  // Normal details header + optional preview + action rows
  const bool isCalc = r->kind == Kind::Calc;
  const bool isFile = r->kind == Kind::File;
  const std::wstring subText = isFile ? MiddleEllipsis(r->target, 42) : !r->sub.empty() ? r->sub : KindName(r->kind);
  const float topPad = gap::xl;
  const float headerH = isCalc ? 128.f : topPad + 48.f + gap::m + 28.f * textScale + gap::xs + 18.f * textScale + gap::l;
  const float previewH = isFile && v.file && (v.file->isImage || v.file->isText) ? std::min(144.f, h * .32f) : 0.f;
  const float divY = headerH + (previewH > 0 ? previewH + gap::l : 0.f);

  Place(v.details, Paint(w, divY + 4, [&, w, pad, topPad, r = *r, subText, isCalc, isFile, headerH, previewH, divY](DC* dc) {
          const float cx = w / 2;
          if (isCalc) {
            Text(dc, r.name, Type::Title, {pad, topPad + 8, w - pad, topPad + 56}, look.c.text, Align::Center);
            Text(dc, std::wstring(ParsePrefix(g.query).body), Type::Body, {pad, topPad + 62, w - pad, topPad + 88}, look.c.text2, Align::Center);
          } else {
            const D2D1_RECT_F ir{cx - 24, topPad, cx + 24, topPad + 48};
            Bitmap bmp = isFile && v.file && v.file->icon ? v.file->icon : r.icon;
            if (bmp) Image(dc, bmp.get(), ir);
            else Glyph(dc, r.glyph ? r.glyph : KindGlyph(r.kind), 36, ir, look.c.text);
            const float titleTop = ir.bottom + gap::m, titleBot = titleTop + 28.f * textScale;
            const float subTop = titleBot + gap::xs, subBot = subTop + 18.f * textScale;
            Text(dc, r.name, Type::Subtitle, {pad, titleTop, w - pad, titleBot}, look.c.text, Align::Center);
            Text(dc, subText, Type::Caption, {pad, subTop, w - pad, subBot}, look.c.text2, Align::Center);
          }
          if (previewH > 0 && v.file) {
            const D2D1_RECT_F box{pad, headerH, w - pad, headerH + previewH};
            Fill(dc, box, kRadius, look.c.card);
            Outline(dc, box, kRadius, look.c.cardStroke);
            if (v.file->isImage && v.file->thumb) ImageContain(dc, v.file->thumb.get(), Grow(box, -gap::xs));
            else if (v.file->isText && !v.file->textSnippet.empty()) TextWrap(dc, v.file->textSnippet, Type::Mono, Grow(box, -gap::s), look.c.text);
          }
          Fill(dc, {pad, divY, w - pad, divY + 1}, 0, look.c.divider);
        }), 0, 0);

  auto acts = ResultActions(*r);
  const float rowH = std::round(36 * textScale);
  float y = divY + 1 + gap::m;
  v.detailsHotFirst = g.hots.size();
  for (auto const& it : acts) {
    if (y + rowH > h - gap::s) break;
    const float rx = gap::s, rw = w - 2 * gap::s;
    Place(v.details, Paint(rw, rowH, [it, rw, rowH](DC* dc) {
            const unsigned col = it.danger ? look.c.critical : look.c.text;
            if (it.glyph) Glyph(dc, it.glyph, 16, {gap::m, 0, gap::m + 16, rowH}, col);
            Text(dc, it.label, Type::Body, {gap::m + 16 + gap::m, 0, rw - gap::s, rowH}, col);
          }), rx, y);
    const size_t idx = g.hots.size();
    Hot& hot = AddHot({dr.left + rx, dr.top + y, dr.left + rx + rw, dr.top + y + rowH}, it.label, kFind, 4, it.act);
    hot.radius = ItemRadius();
    v.actions.push_back({idx, it.act});
    y += rowH + gap::xs;
  }
  v.detailsHotLast = g.hots.size();

  // Optional file metadata under actions if room remains
  if (isFile && v.file && y + 48 < h) {
    const float metaY = y + gap::s;
    const float metaH = h - metaY - gap::s;
    Place(v.details, Paint(w, metaH, [w, pad, f = *v.file, metaH](DC* dc) {
            float my = 0;
            const float lh = 20 * textScale;
            for (auto const& [k, val] : {std::pair{L"Type", &f.type}, {L"Size", &f.sizeText}, {L"Modified", &f.modifiedText}}) {
              if (val->empty() || my + lh > metaH) continue;
              Text(dc, k, Type::Caption, {pad, my, pad + 64, my + lh}, look.c.text2);
              Text(dc, *val, Type::Caption, {pad + 68, my, w - pad, my + lh}, look.c.text);
              my += lh;
            }
          }), 0, metaY);
  }
}

void UpdatePreview() {
  if (!HasDetailsPane()) return;
  Result const* r = Selected();
  const std::wstring path = r && r->kind == Kind::File ? r->target : L"";
  if (path != v.filePath) {
    v.filePath = path;
    v.file.reset();
    if (!path.empty()) RequestFilePreview(g.hwnd, WM_APP_PREVIEW, path, ++v.fileGen, g.iconPx);
  }
  RenderDetails();
}

void ShowEmptyWebButton(bool show, std::wstring const& msg) {
  if (v.emptyBox) {
    Remove(v.emptyBox);
    v.emptyBox = nullptr;
  }
  if (v.emptyBtnHot < g.hots.size()) {
    if (!g.over.list && g.over.i == int(v.emptyBtnHot)) g.over = {};
    if (!g.held.list && g.held.i == int(v.emptyBtnHot)) g.held = {};
    if (v.emptyBtnHot + 1 == g.hots.size()) g.hots.pop_back();
    else g.hots[v.emptyBtnHot].off = true;
  }
  v.emptyBtnHot = size_t(-1);
  if (!show || !g.pages[Find]) return;
  const float x = v.list.view.left, y = v.list.view.top + gap::l, w = v.list.ViewW(), h = 120.f;
  v.emptyBox = g.comp.CreateContainerVisual();
  v.emptyBox.Size({w, h});
  Place(g.pages[Find], v.emptyBox, x, y);
  Place(v.emptyBox, Paint(w, 44, [w, msg](DC* dc) {
          Text(dc, msg, Type::Body, {gap::l, 0, w - gap::l, 24}, look.c.text2);
          if (g.filesPending) Text(dc, L"Searching files\x2026", Type::Caption, {gap::l, 24, w - gap::l, 44}, look.c.text3);
        }), 0, 0);
  if (!g.query.empty() && !g.procsLoading) {
    const float btnW = 148, btnH = std::round(34 * textScale);
    v.emptyBtnHot = g.hots.size();
    Hot& b = Button(v.emptyBox, {gap::l, 52, gap::l + btnW, 52 + btnH}, L"Search the web", kFind, 3, [] {
      Do({Kind::Web, L"Search the web", {}, g.query}, Act::Open);
    }, true);
    b.r = Move(b.r, x, y);
  }
}

struct Section {
  std::wstring title;
  std::vector<Result> results;
};

std::vector<Section> FindProcesses() {
  std::vector<Section> out;
  for (auto& r : SearchProcesses(g.procs, g.query)) {
    if (r.kind == Kind::Section) out.push_back({r.name});
    else if (!out.empty()) out.back().results.push_back(std::move(r));
  }
  return out;
}

std::vector<Section> FindFiles() {
  if (g.query.empty()) return {{L"Recent files", g.recentFiles}};
  Section files{L"Files", g.files};
  for (auto& f : files.results) {
    const int m = MatchQuery(f.name, g.query, &f.hit);
    f.hitLen = m == 0 || m == 1 ? g.query.size() : 0;
  }
  return {std::move(files)};
}

std::vector<Section> FindAll() {
  const ParsedQuery pq = ParsePrefix(g.query);
  auto found = Search(g.query, g.chip, g.apps, g.files, g.set.used, g.set.settings, g.tasks, g.windows);
  if (found.empty()) return {};
  if (pq.prefix != Prefix::None || g.chip != ChipAll) return {{L"Results", std::move(found)}};

  // Best match (top result) + grouped sections (max 4 of each in All)
  Section best{L"Best match"};
  best.results.push_back(std::move(found[0]));
  Section wins{L"Open windows"}, apps{L"Apps"}, sets{L"Settings"}, files{L"Files"}, cmds{L"Commands"}, web{L"Web"};
  for (size_t i = 1; i < found.size(); ++i) {
    auto& r = found[i];
    Section* dst = &apps;
    if (r.kind == Kind::Window) dst = &wins;
    else if (r.kind == Kind::App) dst = &apps;
    else if (r.kind == Kind::Setting) dst = &sets;
    else if (r.kind == Kind::File) dst = &files;
    else if (r.kind == Kind::Command || r.kind == Kind::Power || r.kind == Kind::Run || r.kind == Kind::Calc) dst = &cmds;
    else if (r.kind == Kind::Web) dst = &web;
    if (dst->results.size() < 4) dst->results.push_back(std::move(r));
  }
  return {std::move(best), std::move(wins), std::move(apps), std::move(sets), std::move(files), std::move(cmds), std::move(web)};
}

Row BestMatchRow(Result const& r) {
  Row row;
  row.name = r.name;
  row.value = KindName(r.kind);
  row.role = ROLE_SYSTEM_LISTITEM;
  row.h = std::round(64 * textScale);
  row.key = std::format(L"best\n{}\n{}\n{}\n{} {}", int(r.kind), r.name, r.target, r.hit, r.hitLen);
  const std::wstring sub = r.kind == Kind::Calc ? L"Calculator" : r.kind == Kind::File ? ShortFolder(r.target) : !r.sub.empty() ? r.sub : KindName(r.kind);
  row.paint = [r, sub, h = row.h](DC* dc, float w) {
    const float x = gap::l, icon = 32.f, tx = x + icon + gap::m, mid = h / 2;
    if (r.icon) Image(dc, r.icon.get(), {x, mid - icon / 2, x + icon, mid + icon / 2});
    else Glyph(dc, r.glyph ? r.glyph : KindGlyph(r.kind), 24, {x, mid - icon / 2, x + icon, mid + icon / 2}, look.c.text);
    TextHit(dc, r.name, Type::Strong, {tx, mid - 20 * textScale, w - gap::l, mid}, look.c.text, r.hit, r.hitLen);
    Text(dc, sub, Type::Caption, {tx, mid, w - gap::l, mid + 18 * textScale}, look.c.text2);
  };
  return row;
}

Row LiteBestRow(Result const& r) {
  Row row;
  row.name = r.name;
  row.value = KindName(r.kind);
  row.role = ROLE_SYSTEM_LISTITEM;
  row.h = std::round((g.set.compact ? 44.f : 50.f) * textScale);
  const bool openWin = HasOpenAnother(r);
  const std::wstring rightTag = !r.badge.empty() ? r.badge
                                : r.kind == Kind::Setting && !r.sub.empty() ? r.sub
                                : r.kind == Kind::App ? L""
                                : KindName(r.kind);
  const std::wstring sub = r.kind == Kind::Calc ? L"Press Enter to copy"
                           : r.kind == Kind::File ? ShortFolder(r.target)
                           : r.kind == Kind::Run ? L"Run command"
                           : r.kind == Kind::Window ? r.sub
                           : r.kind == Kind::App ? (openWin ? L"Running" : L"App")
                           : L"";
  row.key = std::format(L"lbest\n{}\n{}\n{}\n{} {} {}", int(r.kind), r.name, r.target, r.hit, r.hitLen, openWin);
  row.paint = [r, sub, rightTag, openWin, h = row.h](DC* dc, float w) {
    const float x = 16.f, icon = g.set.compact ? 24.f : 28.f, tx = x + icon + 12.f, mid = h / 2;
    if (r.icon) Image(dc, r.icon.get(), {x, mid - icon / 2, x + icon, mid + icon / 2});
    else Glyph(dc, r.glyph ? r.glyph : KindGlyph(r.kind), 20, {x, mid - icon / 2, x + icon, mid + icon / 2}, look.c.text);

    float right = w - 14.f;
    if (openWin) {
      constexpr wchar_t const* kCap = L"Shift+\x21B5";
      DrawKeycap(dc, kCap, right, mid);
      right -= std::max(24.f, std::ceil(TextWidth(kCap, Type::Caption)) + 12.f) + 8.f;
      const float hw = std::ceil(TextWidth(L"Open another", Type::Caption)) + 2.f;
      if (right - tx > hw + 60.f) {
        Text(dc, L"Open another", Type::Caption, {right - hw, 0, right, h}, look.c.text2, Align::Right);
        right -= hw + 10.f;
      }
    } else if (!HasDetailsPane()) {
      DrawKeycap(dc, L"\x21B5", right, mid);
      right -= 32.f;
      if (!rightTag.empty()) {
        const float tw = std::min(TextWidth(rightTag, Type::Caption) + 2.f, (right - tx) * .4f);
        if (right - tx > tw + 60.f) {
          Text(dc, rightTag, Type::Caption, {right - tw, 0, right, h}, look.c.text2, Align::Right);
          right -= tw + 10.f;
        }
      }
    } else if (!rightTag.empty()) {
      const float tw = std::min(TextWidth(rightTag, Type::Caption) + 2.f, (right - tx) * .4f);
      if (right - tx > tw + 60.f) {
        Text(dc, rightTag, Type::Caption, {right - tw, 0, right, h}, look.c.text2, Align::Right);
        right -= tw + 10.f;
      }
    }
    if (r.kind == Kind::Calc) {
      Text(dc, r.name, Type::Subtitle, {tx, mid - 18 * textScale, right, mid + 2 * textScale}, look.c.text);
      Text(dc, sub, Type::Caption, {tx, mid + 2 * textScale, right, mid + 18 * textScale}, look.c.text2);
    } else if (!sub.empty()) {
      TextHit(dc, r.name, Type::Strong, {tx, mid - 17 * textScale, right, mid + 1 * textScale}, look.c.text, r.hit, r.hitLen);
      Text(dc, sub, Type::Caption, {tx, mid + 1 * textScale, right, mid + 17 * textScale}, look.c.text2);
    } else {
      TextHit(dc, r.name, Type::Strong, {tx, 0, right, h}, look.c.text, r.hit, r.hitLen);
    }
  };
  return row;
}

Row LiteResultRow(Result const& r) {
  Row row;
  row.name = r.name;
  row.value = KindName(r.kind);
  row.role = ROLE_SYSTEM_LISTITEM;
  row.h = RowH();
  const std::wstring detail = r.kind == Kind::File ? ShortFolder(r.target) : r.kind == Kind::Run ? L"Run command" : L"";
  const std::wstring end = !r.badge.empty() ? r.badge
                           : r.kind == Kind::Setting ? (!r.sub.empty() ? r.sub : L"Settings")
                           : r.kind == Kind::App ? L""
                           : KindName(r.kind);
  row.key = std::format(L"lrow\n{}\n{}\n{}\n{}\n{} {}", int(r.kind), r.name, detail, end, r.hit, r.hitLen);
  row.paint = [r, detail, end, h = row.h](DC* dc, float w) {
    const float x = 16.f, icon = g.set.compact ? 18.f : 22.f, tx = x + icon + 12.f, mid = h / 2;
    if (r.icon) Image(dc, r.icon.get(), {x, mid - icon / 2, x + icon, mid + icon / 2});
    else Glyph(dc, r.glyph ? r.glyph : KindGlyph(r.kind), 15, {x, 0, x + icon, h}, look.c.text);
    float right = w - 14.f;
    if (!end.empty()) {
      const float ew = std::min(TextWidth(end, Type::Caption) + 2.f, (right - tx) * .42f);
      Text(dc, end, Type::Caption, {right - ew, 0, right, h}, look.c.text2, Align::Right);
      right -= ew + 10.f;
    }
    const float nw = std::min(TextWidth(r.name, r.hitLen ? Type::Strong : Type::Body) + 2.f, right - tx);
    TextHit(dc, r.name, Type::Body, {tx, 0, tx + nw, h}, look.c.text, r.hit, r.hitLen);
    if (!detail.empty() && right - tx - nw > 44.f)
      Text(dc, detail, Type::Caption, {tx + nw + 8.f, 1, right, h + 1}, look.c.text2);
  };
  return row;
}

Row ResultRow(Result const& r) {
  if (r.kind == Kind::Calc) {
    Row row;
    row.name = r.name, row.role = ROLE_SYSTEM_LISTITEM;
    row.h = std::round(56 * textScale);
    row.key = L"calc" + g.query + r.name;
    row.paint = [name = r.name, h = row.h](DC* dc, float w) { Text(dc, name, Type::Title, {gap::l, 0, w - gap::l, h}, look.c.text); };
    return row;
  }
  std::wstring detail = r.kind == Kind::File ? ShortFolder(r.target) : r.sub, end = r.badge;
  if (r.kind == Kind::App || detail == r.name || detail == L"Settings") detail.clear();
  Row row = TextRow({r.icon, r.glyph ? r.glyph : KindGlyph(r.kind), r.name, std::move(detail), std::move(end), r.hit, r.hitLen});
  row.key += std::format(L"\n{} {}", int(r.kind), r.target);
  return row;
}
}  // namespace

void DropSearch() {
  const unsigned gen = v.fileGen;
  v = {};
  v.fileGen = gen;
}

wchar_t const* SearchPrompt() {
  if (g.view == View::Files) return L"Search files and folders";
  if (g.view == View::Processes) return L"End process: type a name or PID";
  if (Lite()) return L"Search apps, settings and files";
  return Bar() ? L"Search apps, files, settings, and commands" : L"Search for apps, settings, and files";
}

void AskConfirm(Result const& r) {
  if (!HasDetailsPane()) {
    const std::wstring actLabel = r.kind == Kind::Process ? L"End " + r.name : r.name;
    g.anchor = RectOf({&v.list, v.list.sel});
    OpenMenu({
        {r.glyph ? r.glyph : KindGlyph(r.kind), {}, actLabel, [r] { Run(g.hwnd, WM_APP_DONE, r, Act::Open); }, nullptr, {}, false, true},
        {L"\xE711", {}, L"Cancel", [] {}, nullptr, {}, true, false},
    }, true);
    return;
  }
  v.confirm = r;
  RenderDetails();
}

bool ConfirmOpen() { return v.confirm.has_value(); }

void CloseConfirm() {
  if (!v.confirm) return;
  v.confirm.reset();
  RenderDetails();
  SetOver({});
}

std::vector<MenuItem> ResultActions(Result const& r) {
  constexpr Key enter{VK_RETURN}, locate{'O', true};
  const std::wstring t = r.target;
  auto run = [&](wchar_t const* glyph, wchar_t const* label, Act act = Act::Open, Key key = {}, bool line = false, bool danger = false) {
    return MenuItem{glyph, {}, label, [r, act] { Do(r, act); }, nullptr, key, line, danger};
  };
  switch (r.kind) {
    case Kind::App: {
      std::vector<MenuItem> out;
      if (OpenWindow const* ow = FindOpenWindowForApp(r.name)) {
        Result winRes{Kind::Window, ow->title, ow->app, std::to_wstring(uintptr_t(ow->hwnd))};
        out.push_back({L"\xE737", {}, L"Switch to window", [winRes] { Do(winRes, Act::Open); }, nullptr, enter});
        out.push_back(run(L"\xE8A7", L"Open another window", Act::Open, {VK_RETURN, false, true}));
      } else {
        out.push_back(run(L"\xE8A7", L"Open", Act::Open, enter));
      }
      if (!IsPackaged(t)) out.push_back(run(L"\xEA18", L"Run as administrator", Act::Admin, {VK_RETURN, true, true}));
      out.push_back(run(L"\xE838", L"Open file location", Act::Location, locate));
      const bool pinned = Pinned(t);
      out.push_back({pinned ? L"\xE77A" : L"\xE718", {}, pinned ? L"Unpin from Start" : L"Pin to Start", [t, pinned] {
                       if (pinned) Unpin(g.set.pins, t);
                       else g.set.pins.push_back({L"", {t}});
                       PinsChanged();
                       Say(pinned ? L"Unpinned" : L"Pinned");
                       RenderDetails();
                     }, nullptr, {'P', true}, true});
      out.push_back(run(L"\xE74D", IsPackaged(t) ? L"App settings" : L"Uninstall", Act::Uninstall, {}, true));
      return out;
    }
    case Kind::File:
      return {run(L"\xE8A7", L"Open", Act::Open, enter),
              run(L"\xE838", L"Open file location", Act::Location, locate),
              run(L"\xE756", L"Open in Terminal", Act::Terminal),
              CopyItem(L"Copy path", t, {'C', true, false}, true),
              run(L"\xE74D", L"Delete", Act::Recycle, {VK_DELETE, true}, true, true)};
    case Kind::Calc:
      return {run(L"\xE8C8", L"Copy answer", Act::Open, enter),
              CopyItem(L"Copy calculation", std::wstring(ParsePrefix(g.query).body))};
    case Kind::Run:
      return {run(L"\xE756", L"Run", Act::Open, enter), CopyItem(L"Copy command", t)};
    case Kind::Process: {
      std::vector<MenuItem> out{run(L"\xE711", L"End process", Act::Open, enter, false, true)};
      for (auto const& p : g.procs)
        if (std::to_wstring(p.pid) == t && !p.path.empty())
          out.push_back({L"\xE838", {}, L"Open file location", [n = p.name, path = p.path] { Do({Kind::File, n, {}, path}, Act::Location); }, nullptr, locate});
      out.push_back(CopyItem(L"Copy name", r.name, {'C', true, false}, true));
      out.push_back(CopyItem(L"Copy process ID", t));
      return out;
    }
    case Kind::Command:
      return {run(L"\xE756", L"Run", Act::Open, enter)};
    case Kind::Window: {
      std::vector<MenuItem> out{run(L"\xE737", L"Switch to window", Act::Open, enter)};
      if (Entry const* a = FindAppForWindow(r.sub))
        out.push_back({L"\xE8A7", {}, L"Open another window", [n = a->name, t = a->target] { Open(n, t); }, nullptr, {VK_RETURN, false, true}});
      out.push_back(run(L"\xE711", L"Close window", Act::Close, {}, true, true));
      return out;
    }
    case Kind::Prefix:
      return {{L"\xE721", {}, L"Use", [t] {
                 SetWindowTextW(g.edit, t.c_str());
                 SendMessageW(g.edit, EM_SETSEL, t.size(), t.size());
               }, nullptr, enter}};
    case Kind::Web:
      return {run(L"\xE774", L"Search the web", Act::Open, enter)};
    default:
      return {run(L"\xE8A7", L"Open", Act::Open, enter)};
  }
}

void RunSelected() {
  if (Result const* r = Selected()) ResultActions(*r).front().act();
}

void SelectedMenu() {
  Result const* r = Selected();
  if (!r) return;
  g.anchor = RectOf(g.over && !g.over.list ? g.over : Focus{&v.list, v.list.sel});
  OpenMenu(ResultActions(*r));
}

bool SearchKey(UINT vk, bool ctrl, bool shift) {
  List& list = v.list;
  if (vk == VK_UP || vk == VK_DOWN || vk == VK_PRIOR || vk == VK_NEXT || vk == VK_HOME || vk == VK_END) {
    if (v.confirm) return true;
    int to = list.sel;
    if (vk == VK_HOME) to = list.Next(-1, 1);
    else if (vk == VK_END) to = list.Next(int(list.rows.size()), -1);
    else {
      const int dir = vk == VK_DOWN || vk == VK_NEXT ? 1 : -1;
      for (int steps = vk == VK_UP || vk == VK_DOWN ? 1 : std::max(1, int(list.ViewH() / RowH()) - 1); steps > 0; --steps) to = list.Next(to, dir);
    }
    if (to >= 0 && to != list.sel) {
      list.Select(to);
      list.Show(to);
      UpdatePreview();
    }
    return true;
  }
  if (vk == VK_RIGHT && HasDetailsPane() && !v.actions.empty()) {
    DWORD a = 0, b = 0;
    SendMessageW(g.edit, EM_GETSEL, WPARAM(&a), LPARAM(&b));
    const size_t len = g.query.size();
    if ((a == len && b == len) || g.ring) {
      SetOver({nullptr, int(v.actions[0].hotIdx)}, true);
      return true;
    }
  }
  if (vk == VK_LEFT && HasDetailsPane() && g.ring && g.over && !g.over.list && size_t(g.over.i) >= v.detailsHotFirst && size_t(g.over.i) < v.detailsHotLast) {
    SetOver({});
    return true;
  }
  Result const* r = Selected();
  if (!r) return false;
  if (vk == 'K' && ctrl) return SetOver({}), SelectedMenu(), true;
  g.anchor = RectOf({&list, list.sel});
  if (vk == 'C' && ctrl && !shift) {
    DWORD a = 0, b = 0;
    SendMessageW(g.edit, EM_GETSEL, WPARAM(&a), LPARAM(&b));
    if (a != b) return false;
    if (r->kind == Kind::Calc) return CopyClipboardText(r->target) ? Say(L"Copied") : Say(L"Clipboard busy", true), true;
    if (r->kind == Kind::File) return CopyClipboardText(r->target) ? Say(L"Copied") : Say(L"Clipboard busy", true), true;
  }
  if (vk == 'E' && ctrl) {  // keep Ctrl+E as alias for Ctrl+O (Open file location)
    for (auto& item : ResultActions(*r))
      if (item.key.vk == 'O' && item.key.ctrl) return item.act(), true;
  }
  for (auto& item : ResultActions(*r))
    if (item.key.vk == vk && item.key.ctrl == ctrl && item.key.shift == shift) return item.act(), true;
  return false;
}

void ShowPreview(std::unique_ptr<FilePreview> p, unsigned gen) {
  if (gen != v.fileGen) return;
  v.file = std::move(p);
  RenderDetails();
}

void UpdateResults() {
  TurnPage();
  if (Visible() != Find || !v.list.clip) return;
  v.confirm.reset();

  if (Lite()) {
    const bool showTabs = LiteShowsTabs();
    const bool withDetails = HasDetailsPane();
    const float top = v.area.top + (showTabs ? TabsH() : 0.f);
    const float listRight = withDetails ? v.area.left + std::floor((v.area.right - v.area.left - gap::m) * .52f) : v.area.right;
    if (v.tabs.labels) v.tabs.Show(showTabs);
    if (v.list.view.top != top || v.list.view.right != listRight) {
      v.list.Set({});
      v.list.view = {v.area.left, top, listRight, v.area.bottom};
      v.list.clip.Offset(Snap(v.area.left, top));
      v.list.clip.Size({v.list.ViewW(), v.list.ViewH()});
      if (withDetails && v.details) {
        v.detailsRect = {listRight + gap::m, top, v.area.right, v.area.bottom};
        v.details.Offset(Snap(v.detailsRect.left, v.detailsRect.top));
        v.details.Size({v.detailsRect.right - v.detailsRect.left, v.detailsRect.bottom - v.detailsRect.top});
      }
    }
    g.results.clear();
    std::vector<Row> rows;
    if (g.view == View::Root) {
      auto found = Search(g.query, g.chip, g.apps, g.files, g.set.used, g.set.settings, g.tasks, g.windows);
      for (size_t i = 0; i < found.size(); ++i) {
        auto& r = found[i];
        Row row = i == 0 ? LiteBestRow(r) : LiteResultRow(r);
        const int idx = int(g.results.size());
        row.act = [r, idx] {
          v.list.Select(idx, false);
          UpdatePreview();
          auto acts = ResultActions(r);
          if (GetKeyState(VK_SHIFT) < 0)
            for (auto& a : acts)
              if (a.key.vk == VK_RETURN && a.key.shift && !a.key.ctrl) return a.act();
          acts.front().act();
        };
        row.menu = [r] { OpenMenu(ResultActions(r)); };
        rows.push_back(std::move(row));
        g.results.push_back(std::move(r));
      }
    } else {
      auto sections = g.view == View::Processes ? FindProcesses() : FindFiles();
      for (auto& s : sections) {
        if (s.results.empty()) continue;
        rows.push_back(Heading(s.title));
        g.results.push_back({Kind::Section, s.title});
        for (auto& r : s.results) {
          Row row = LiteResultRow(r);
          const int idx = int(g.results.size());
          row.act = [r, idx] {
            v.list.Select(idx, false);
            UpdatePreview();
            ResultActions(r).front().act();
          };
          row.menu = [r] { OpenMenu(ResultActions(r)); };
          rows.push_back(std::move(row));
          g.results.push_back(std::move(r));
        }
      }
    }
    const bool empty = rows.empty();
    ShowEmptyWebButton(empty, g.procsLoading ? L"Loading running processes\x2026" : g.query.empty() ? L"Type to search" : L"No results for \"" + g.query + L"\"");
    v.list.Set(std::move(rows));
    if (v.list.sel < 0 && !v.list.rows.empty()) v.list.Select(v.list.Next(-1, 1), false);
    UpdatePreview();
    return;
  }

  const float top = v.area.top + (g.view == View::Root ? TabsH() : gap::xs);
  const float listW = std::floor((v.area.right - v.area.left - gap::m) * .52f);
  const float listRight = v.area.left + listW;
  if (v.list.view.right != listRight || v.list.view.top != top) {
    v.tabs.Show(g.view == View::Root);
    v.list.Set({});
    v.list.view.top = top, v.list.view.right = listRight;
    v.list.clip.Offset(Snap(v.area.left, top));
    v.list.clip.Size({v.list.ViewW(), v.list.ViewH()});
    v.detailsRect = {listRight + gap::m, top, v.area.right, v.area.bottom};
    if (v.details) {
      v.details.Offset(Snap(v.detailsRect.left, v.detailsRect.top));
      v.details.Size({v.detailsRect.right - v.detailsRect.left, v.detailsRect.bottom - v.detailsRect.top});
    }
  }

  g.results.clear();
  std::vector<Row> rows;
  auto sections = g.view == View::Processes ? FindProcesses() : g.view == View::Files ? FindFiles() : FindAll();
  for (auto& s : sections) {
    if (s.results.empty()) continue;
    const bool isBest = s.title == L"Best match";
    rows.push_back(Heading(s.title));
    g.results.push_back({Kind::Section, s.title});
    for (auto& r : s.results) {
      Row row = isBest ? BestMatchRow(r) : ResultRow(r);
      const int idx = int(g.results.size());
      row.act = [r, idx] {
        v.list.Select(idx, false);
        UpdatePreview();
        ResultActions(r).front().act();
      };
      row.menu = [r] { OpenMenu(ResultActions(r)); };
      rows.push_back(std::move(row));
      g.results.push_back(std::move(r));
    }
  }
  const bool empty = rows.empty();
  ShowEmptyWebButton(empty, g.procsLoading ? L"Loading running processes\x2026" : g.query.empty() ? L"Type to search" : L"No results for \"" + g.query + L"\"");
  v.list.Set(std::move(rows));
  if (v.list.sel < 0 && v.list.rows.size() > 1) v.list.Select(v.list.Next(-1, 1), false);
  UpdatePreview();
}

void AskFiles() {
  ++g.gen;
  const bool more = g.view == View::Files || g.chip == ChipFiles;
  const bool want = g.view == View::Files || (g.view == View::Root && g.set.files && (g.chip == ChipAll || g.chip == ChipFiles));
  g.filesPending = want && !g.query.empty();
  FileSearch(g.hwnd, WM_APP_FILES, want ? g.query : L"", g.gen, g.iconPx, more ? 40 : 6);
}

static bool s_cmdsLoaded = false, s_tasksLoaded = false;

static void EnsureSearchIndexes() {
  if (!s_cmdsLoaded) {
    s_cmdsLoaded = true;
    Background([] {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
      LoadCommands();
      OnUi([] { if (g.shown && Visible() == Find) UpdateResults(); });
    });
  }
  if (!s_tasksLoaded && g.set.settings && g.tasks.empty()) {
    s_tasksLoaded = true;
    Background([] {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
      auto tasks = std::make_shared<std::vector<Entry>>(LoadTasks());
      OnUi([tasks] {
        g.tasks = std::move(*tasks);
        if (g.shown && Visible() == Find) UpdateResults();
      });
    });
  }
}

void OnQuery() {
  std::wstring q(GetWindowTextLengthW(g.edit), L'\0');
  GetWindowTextW(g.edit, q.data(), int(q.size()) + 1);
  if (g.renaming >= 0) return g.rename = std::move(q), UpdateField();
  if (q == g.query) return;
  g.query = std::move(q);
  if (!g.query.empty()) EnsureSearchIndexes();
  CloseMenu();
  CloseLetterGrid();
  v.confirm.reset();
  SetOver({});
  if (v.list.clip) v.list.Select(-1), v.list.Scroll(0, false);
  const std::wstring_view body = ParsePrefix(g.query).body;
  std::erase_if(g.files, [&](Result const& f) { return body.empty() || !NameMatches(f.name, body); });
  AskFiles();
  UpdateResults();
  UpdateField();
}

void SetChip(int chip) {
  g.chip = Chip((chip + kTabCount) % kTabCount);
  v.tabs.Set(g.chip);
  AskFiles();
  if (v.list.clip) v.list.Select(-1), v.list.Scroll(0, false);
  UpdateResults();
}

void SetView(View view) {
  CloseMenu();
  v.confirm.reset();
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
  if (Lite()) {
    const bool showTabs = LiteShowsTabs();
    const bool withDetails = HasDetailsPane();
    const float top = area.top + (showTabs ? TabsH() : 0.f);
    if (Classic()) {
      v.tabs.Build(page, area.left, area.top, {L"All", L"Apps", L"Files", L"Settings", L"Commands"}, kFind, 2, [](int i) { SetChip(i); });
      v.tabs.Set(g.chip);
      v.tabs.Show(showTabs);
    }
    if (withDetails) {
      const float listW = std::floor((area.right - area.left - gap::m) * .52f);
      v.list.Build(page, {area.left, top, area.left + listW, area.bottom}, Find, 3);
      v.detailsRect = {area.left + listW + gap::m, top, area.right, area.bottom};
      v.details = g.comp.CreateContainerVisual();
      v.details.Size({v.detailsRect.right - v.detailsRect.left, v.detailsRect.bottom - v.detailsRect.top});
      Place(page, v.details, v.detailsRect.left, v.detailsRect.top);
    } else {
      v.list.Build(page, {area.left, top, area.right, area.bottom}, Find, 3);
      v.details = nullptr;
    }
    return;
  }
  const float top = area.top + TabsH();
  const float listW = std::floor((area.right - area.left - gap::m) * .52f);
  v.tabs.Build(page, area.left + gap::xs, area.top, {L"All", L"Apps", L"Files", L"Settings", L"Commands"}, kFind, 2, [](int i) { SetChip(i); });
  v.tabs.Set(g.chip);
  v.list.Build(page, {area.left, top, area.left + listW, area.bottom}, Find, 3);
  v.detailsRect = {area.left + listW + gap::m, top, area.right, area.bottom};
  v.details = g.comp.CreateContainerVisual();
  v.details.Size({v.detailsRect.right - v.detailsRect.left, v.detailsRect.bottom - v.detailsRect.top});
  Place(page, v.details, v.detailsRect.left, v.detailsRect.top);
}
