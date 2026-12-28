// Controls: highlights, lists with their scroll bar, tabs, buttons, the search box, and moving over them with mouse and keyboard.
#include "ui.h"
#include <cfloat>
#include <dwmapi.h>
#include <windows.ui.composition.interop.h>

float3 Snap(float x, float y) { return {std::round(x * g.scale) / g.scale, std::round(y * g.scale) / g.scale, 0}; }

void Place(wuc::ContainerVisual const& parent, wuc::Visual const& v, float x, float y) {
  v.Offset(Snap(x, y));
  parent.Children().InsertAtTop(v);
}

void Remove(wuc::Visual const& v) {
  if (auto parent = v ? v.Parent() : nullptr) parent.Children().Remove(v);
}

// ---- highlights

void Plate::Build(wuc::ContainerVisual const& parent, unsigned argb, float radius, float outline) {
  v = g.comp.CreateShapeVisual();
  shape = g.comp.CreateRoundedRectangleGeometry();
  brush = g.comp.CreateColorBrush(WinColor(argb));
  auto s = g.comp.CreateSpriteShape(shape);
  if (outline > 0) s.StrokeBrush(brush), s.StrokeThickness(outline);
  else s.FillBrush(brush);
  inset = outline / 2;
  shape.Offset({inset, inset});
  shape.CornerRadius({radius - inset, radius - inset});
  v.Shapes().Append(s);
  parent.Children().InsertAtTop(v);
}

void Plate::Put(D2D1_RECT_F r, bool slide) {
  const float3 at = Snap(r.left, r.top);
  const float2 size{r.right - r.left, r.bottom - r.top};
  v.Size(size);
  shape.Size({size.x - 2 * inset, size.y - 2 * inset});
  slide ? Animate(v, L"Offset", std::nullopt, at, kMove) : SetNow(v, L"Offset", at);
}

// A contrast theme's highlight color needs its own text color, so highlights are outlines there and the text stays as it is.
static void HighlightPlate(Plate& p, wuc::ContainerVisual const& parent) {
  const float rad = ItemRadius();
  look.highContrast ? p.Build(parent, Accent(), rad, 2) : p.Build(parent, look.c.hover, rad);
  p.v.Opacity(0);
}

void Hover::Build(wuc::ContainerVisual const& parent) {
  for (auto& p : plate) HighlightPlate(p, parent);
}

void Hover::Show(D2D1_RECT_F r, float radius) {
  Hide();
  Plate& p = plate[now ^= 1];
  if (!look.highContrast) p.brush.Color(WinColor(look.c.hover));
  p.shape.CornerRadius({radius - p.inset, radius - p.inset});
  p.Put(r);
  Animate(p.v, L"Opacity", 0.f, 1.f, kFade);
  on = true;
}

void Hover::Hide() {
  if (std::exchange(on, false)) Animate(plate[now].v, L"Opacity", std::nullopt, 0.f, kFade);
}

void Hover::Press(bool down) {
  if (on && !look.highContrast) plate[now].brush.Color(WinColor(down ? look.c.pressed : look.c.hover));
}

// ---- lists

void List::Build(wuc::ContainerVisual const& parent, D2D1_RECT_F at, Page on, int tabGroup) {
  *this = {};
  view = at, page = on, group = tabGroup;
  clip = g.comp.CreateContainerVisual();
  clip.Size({ViewW(), ViewH()});
  clip.Clip(g.comp.CreateInsetClip());
  Place(parent, clip, view.left, view.top);
  body = g.comp.CreateContainerVisual();
  clip.Children().InsertAtTop(body);
  hover.Build(body);
  HighlightPlate(pick, body);
  bar.Build(pick.v, Accent(), Lite() ? 2.f : 1.5f);
  stack = g.comp.CreateContainerVisual();
  body.Children().InsertAtTop(stack);
  track.Build(clip, look.c.hover, 6);
  track.v.Opacity(0);
  track.Put({ViewW() - 12, 0, ViewW(), ViewH()});
  thumb.Build(clip, look.c.controlStrong, 1);
  thumb.v.IsVisible(false);
  g.lists.push_back(this);
}

// Draws the rows between top and bottom and half a view around them; drops those more than a view and a half away.
void List::Ensure(float top, float bottom, bool fade) {
  const float room = ViewH() / 2, w = ViewW();
  for (auto& r : rows) {
    if (r.y + r.h > top - room && r.y < bottom + room) {
      if (r.v || !r.paint) continue;
      r.v = ::Paint(w, r.h, [&](DC* dc) { r.paint(dc, w); });
      Place(stack, r.v, 0, r.y);
      if (fade) Animate(r.v, L"Opacity", 0.f, 1.f, kEnter);
    } else if (r.v && (r.y + r.h < top - 3 * room || r.y > bottom + 3 * room)) {
      Remove(r.v);
      r.v = nullptr;
    }
  }
}

void List::Set(std::vector<Row> next, bool slide) {
  if (!clip) return;
  const bool lit = g.over.list == this;
  const std::wstring picked = sel >= 0 ? rows[sel].key : L"", over = lit ? rows[g.over.i].key : L"";
  std::map<std::wstring_view, Row*> old;
  for (auto& r : rows)
    if (r.v) old.try_emplace(r.key, &r);
  int newSel = -1, newOver = -1;
  float y = 0;
  for (size_t i = 0; i < next.size(); ++i) {
    Row& r = next[i];
    r.y = y, y += r.h;
    if (sel >= 0 && newSel < 0 && r.key == picked) newSel = int(i);
    if (lit && newOver < 0 && r.key == over) newOver = int(i);
    const auto was = old.find(r.key);
    if (was == old.end() || !was->second->v || was->second->h != r.h) continue;
    r.v = std::exchange(was->second->v, nullptr);
    if (was->second->y == r.y) continue;
    if (slide) Animate(r.v, L"Offset", std::nullopt, Snap(0, r.y), kEnter);
    else SetNow(r.v, L"Offset", Snap(0, r.y));
  }
  for (auto& r : rows) Remove(r.v);
  rows = std::move(next);
  height = y;
  if (lit && newOver < 0 && g.over.i < int(rows.size()) && !rows[g.over.i].rest) newOver = g.over.i;  // a folder that opened, or what took the place
  if (lit) g.over = newOver >= 0 ? Focus{this, newOver} : Focus{};
  scroll = std::clamp(scroll, 0.f, Most());
  SetNow(body, L"Offset", Snap(0, -scroll));
  if (onScroll) onScroll(scroll);
  Ensure(scroll, scroll + ViewH(), slide);
  sel = -2;  // so Select moves the plate also when the number is the same
  Select(newSel, false);
  MoveThumb(false);
  if (!lit) return;
  hover.Hide();
  if (g.over) hover.Show(Move(Rect(g.over.i), -view.left, scroll - view.top), ItemRadius());
}

void List::Scroll(float to, bool glide) {
  if (!clip) return;
  const float was = scroll;
  scroll = std::clamp(to, 0.f, Most());
  if (scroll == was) return;
  if (std::fabs(scroll - was) > 3 * ViewH()) glide = false;  // the rows in between are not drawn
  Ensure(std::min(was, scroll), std::max(was, scroll) + ViewH(), false);
  const float3 at = Snap(0, -scroll);
  glide ? Animate(body, L"Offset", std::nullopt, at, kEnter) : SetNow(body, L"Offset", at);
  if (onScroll) onScroll(scroll);
  MoveThumb(glide);
}

void List::Show(int i) {
  if (i < 0 || i >= int(rows.size())) return;
  const float top = i == 0 || (i == 1 && rows[0].rest) ? 0 : rows[i].y, bottom = rows[i].y + rows[i].h;
  if (top < scroll) Scroll(top);
  else if (bottom > scroll + ViewH()) Scroll(bottom - ViewH());
}

void List::Select(int i, bool slide) {
  if (i == sel || !clip) return;
  const bool was = sel >= 0;
  sel = i;
  if (i < 0) return void(was || !slide ? SetNow(pick.v, L"Opacity", 0.f) : void());
  const auto r = Move(Rect(i), -view.left, scroll - view.top);
  pick.Put(r, slide && was);
  const float mid = (r.bottom - r.top) / 2;
  if (Lite()) bar.Put({4, mid - 2, 8, mid + 2});
  else bar.Put({0, mid - 8, 3, mid + 8});
  SetNow(pick.v, L"Opacity", 1.f);
  if (g.shown) NotifyWinEvent(EVENT_OBJECT_FOCUS, g.hwnd, OBJID_CLIENT, AccessChild({this, i}));
}

int List::Next(int from, int dir) const {
  for (int i = from + dir; i >= 0 && i < int(rows.size()); i += dir)
    if (!rows[i].rest) return i;
  return from;
}

int List::At(float x, float y) const {
  if (!In(view, x, y)) return -1;
  const float at = y - view.top + scroll;
  for (size_t i = 0; i < rows.size(); ++i)
    if (at >= rows[i].y && at < rows[i].y + rows[i].h) return rows[i].rest ? -1 : int(i);
  return -1;
}

D2D1_RECT_F List::Rect(int i) const {
  Row const& r = rows[i];
  const float top = view.top + r.y - scroll;
  return {view.left + 4, top + 2, view.right - 4, top + r.h - 2};
}

// ---- the scroll bar: thin, and wide enough to drag once the mouse rests on it

D2D1_RECT_F List::Thumb() const {
  const float h = std::min(ViewH(), std::max(30.f, ViewH() * ViewH() / std::max(1.f, height)));
  const float y = Most() > 0 ? scroll / Most() * (ViewH() - h) : 0, right = ViewW() - 3;
  return {right - (wide ? 6 : 2), y + 2, right, y + h - 2};
}

void List::MoveThumb(bool glide) {
  thumb.v.IsVisible(Most() > .5f);
  const auto r = Thumb();
  thumb.shape.CornerRadius({(r.right - r.left) / 2, (r.right - r.left) / 2});
  thumb.Put(r);
  if (glide) Animate(thumb.v, L"Offset", std::nullopt, Snap(r.left, r.top), kEnter);
}

void List::Widen(bool on) {
  if (on == wide || !clip) return;
  wide = on;
  Animate(track.v, L"Opacity", std::nullopt, on ? 1.f : 0.f, kFade);
  MoveThumb(false);
}

static List* s_bar = nullptr;   // the list whose scroll bar the mouse is on
static List* s_drag = nullptr;  // or drags
static float s_grab = 0;        // where in the thumb

static List* BarAt(float x, float y) {
  for (auto* l : g.lists)
    if (Live(*l) && l->Most() > .5f && In({l->view.right - 12, l->view.top, l->view.right, l->view.bottom}, x, y)) return l;
  return nullptr;
}

static void HoverBar(List* l) {
  if (l == s_bar) return;
  s_bar = l;
  SetTimer(g.hwnd, kTimerBar, l ? 400 : 2000, nullptr);
}

void BarTimer() {
  KillTimer(g.hwnd, kTimerBar);
  for (auto* l : g.lists) l->Widen(l == s_bar || l == s_drag);
}

bool GrabBar(float x, float y) {
  List* l = BarAt(x, y);
  if (!l) return false;
  l->Widen(true);
  const auto t = Move(l->Thumb(), 0, l->view.top);
  if (y >= t.top && y < t.bottom) s_drag = l, s_grab = y - t.top;
  else l->Scroll(l->scroll + (y < t.top ? -l->ViewH() : l->ViewH()));
  return true;
}

bool DragBar(float y) {
  if (!s_drag) return false;
  const auto t = s_drag->Thumb();
  s_drag->Scroll((y - s_grab - s_drag->view.top) / std::max(1.f, s_drag->ViewH() - (t.bottom - t.top)) * s_drag->Most(), false);
  return true;
}

void DropBar() {
  if (std::exchange(s_drag, nullptr)) SetTimer(g.hwnd, kTimerBar, 2000, nullptr);
}

// ---- rows

float RowH() { return std::round((g.set.compact ? 32.f : 40.f) * textScale); }

Row TextRow(RowText t) {
  Row r;
  r.name = t.name, r.value = t.detail.empty() ? t.end : t.detail;
  r.role = ROLE_SYSTEM_LISTITEM;
  r.h = RowH();
  r.key = std::format(L"{}\n{}\n{}\n{}\n{}\n{} {} {} {}", t.name, t.detail, t.end, t.glyph ? t.glyph : L"", t.arrow ? t.arrow : L"",
                      static_cast<void const*>(t.icon.get()), t.hitLen ? t.hit : 0, t.hitLen, t.indent);
  r.paint = [t = std::move(t), h = r.h](DC* dc, float w) {
    const float x = gap::l + t.indent, mid = h / 2, icon = g.set.compact ? 20.f : 24.f, text = x + icon + gap::m;
    float right = w - gap::l;
    if (t.icon) Image(dc, t.icon.get(), {x, mid - icon / 2, x + icon, mid + icon / 2});
    else if (t.glyph) Glyph(dc, t.glyph, 16, {x, 0, x + icon, h}, look.c.text);
    if (t.arrow) {
      Glyph(dc, t.arrow, 12, {right - 16, 0, right, h}, look.c.text2);
      right -= 16 + gap::s;
    }
    if (!t.end.empty()) {
      const float end = std::min(TextWidth(t.end, Type::Caption) + 1, (right - text) / 2);
      Text(dc, t.end, Type::Caption, {right - end, 0, right, h}, look.c.text2, Align::Right);
      right -= end + gap::m;
    }
    const float name = std::min(TextWidth(t.name, t.hitLen ? Type::Strong : Type::Body) + 1, right - text);
    TextHit(dc, t.name, Type::Body, {text, 0, text + name, h}, look.c.text, t.hit, t.hitLen);
    if (!t.detail.empty() && right - text - name > 40)
      Text(dc, t.detail, Type::Caption, {text + name + gap::s, 1, right, h + 1}, look.c.text2);
  };
  return r;
}

Row Heading(std::wstring text) {
  Row r;
  r.name = text, r.key = L"#" + text;
  r.role = ROLE_SYSTEM_STATICTEXT;
  r.h = std::round(36 * textScale);
  r.rest = true;
  r.paint = [text = std::move(text), h = r.h](DC* dc, float w) { Text(dc, text, Type::Strong, {gap::l, 4, w - gap::l, h}, look.c.text); };
  return r;
}

// ---- buttons and tabs

Hot& AddHot(D2D1_RECT_F r, std::wstring name, unsigned pages, int group, std::function<void()> act) {
  Hot& h = g.hots.emplace_back();
  h.name = std::move(name), h.act = std::move(act);
  h.r = r, h.radius = ItemRadius(), h.pages = pages, h.group = group;
  return h;
}

Hot& IconButton(wuc::ContainerVisual const& parent, D2D1_RECT_F r, wchar_t const* glyph, std::wstring name, unsigned pages, int group, std::function<void()> act) {
  const float w = r.right - r.left, h = r.bottom - r.top;
  const auto v = Paint(w, h, [&](DC* dc) { Glyph(dc, glyph, 16, {0, 0, w, h}, look.c.text); });
  Place(parent, v, r.left, r.top);
  Hot& hot = AddHot(r, std::move(name), pages, group, std::move(act));
  hot.v = v;
  return hot;
}

Hot& Button(wuc::ContainerVisual const& parent, D2D1_RECT_F r, std::wstring label, unsigned pages, int group, std::function<void()> act, bool accent, bool critical) {
  const float w = r.right - r.left, h = r.bottom - r.top;
  Place(parent, Paint(w, h, [&](DC* dc) {
          const unsigned bg = critical ? look.c.critical : accent ? Accent() : look.c.control;
          const unsigned fg = critical ? 0xFFFFFFFFu : accent ? OnAccent() : look.c.text;
          Fill(dc, {0, 0, w, h}, kRadius, bg);
          Outline(dc, {0, 0, w, h}, kRadius, look.highContrast ? look.c.text : look.c.controlStroke);
          Text(dc, label, Type::Body, {gap::s, 0, w - gap::s, h}, fg, Align::Center);
        }), r.left, r.top);
  return AddHot(r, std::move(label), pages, group, std::move(act));
}

void Tabs::Build(wuc::ContainerVisual const& parent, float x, float y, std::vector<std::wstring> tabs, unsigned pages, int group, std::function<void(int)> pick) {
  *this = {};
  names = std::move(tabs);
  first = g.hots.size();
  const float h = std::round(36 * textScale);
  float right = x;
  for (size_t i = 0; i < names.size(); ++i) {
    const float w = std::ceil(TextWidth(names[i], Type::Strong)) + 2 * gap::m;
    Hot& hot = AddHot({right, y, right + w, y + h}, names[i], pages, group, [pick, i] { pick(int(i)); });
    hot.role = ROLE_SYSTEM_PAGETAB;
    right += w + gap::xs;
  }
  labels = Paint(right - x, h, [](DC*) {});
  Place(parent, labels, x, y);
  line.Build(parent, Accent(), 1.5f);
  on = -1;
  Set(0);
}

void Tabs::Set(int i) {
  if (!labels || i == on) return;
  const bool slide = std::exchange(on, i) >= 0;
  const float x = g.hots[first].r.left;
  Repaint(labels, [&](DC* dc) {
    for (size_t k = 0; k < names.size(); ++k) {
      Hot& h = g.hots[first + k];
      h.checked = int(k) == on;
      const auto r = Move(h.r, -x, -h.r.top);
      Text(dc, names[k], h.checked ? Type::Strong : Type::Body, r, h.checked ? look.c.text : look.c.text2, Align::Center);
    }
  });
  const auto r = g.hots[first + on].r;
  const float mid = (r.left + r.right) / 2;
  line.Put({mid - 8, r.bottom - 3, mid + 8, r.bottom}, slide);
}

void Tabs::Show(bool on) {
  labels.IsVisible(on), line.v.IsVisible(on);
  for (size_t i = 0; i < names.size(); ++i) g.hots[first + i].off = !on;
}

// ---- the search box

static struct {
  D2D1_RECT_F r{};
  wuc::SpriteVisual text{nullptr}, caret{nullptr};
  size_t back = 0, clear = 0;  // back: leaves a view; clear: clears query (x button)
  float shift = 0;             // scrolls long text left so the caret stays visible
  std::wstring drawn;
  bool lit = false;
  ULONGLONG since = 0;  // the caret stops blinking a while after the last key, as in Windows
} s_field;

static float FieldX() { return gap::l + 16 + gap::m; }  // where the text starts
static float FieldClearW() { return !g.query.empty() && g.renaming < 0 && Lite() ? 32.f : 0.f; }
static float FieldW() { return std::max(24.f, s_field.r.right - s_field.r.left - FieldX() - gap::l - FieldClearW()); }

static std::wstring const& Typed() { return g.renaming >= 0 ? g.rename : g.query; }

void BuildField(wuc::ContainerVisual const& parent, D2D1_RECT_F r, float radius, bool boxed) {
  s_field = {};
  s_field.r = r;
  const float w = r.right - r.left, h = r.bottom - r.top;
  if (boxed)
    Place(parent, Paint(w, h, [&](DC* dc) {
            Fill(dc, {0, 0, w, h}, radius, Lite() ? look.c.layer : look.c.field);
            if (!Lite() || look.highContrast)
              Outline(dc, {0, 0, w, h}, radius, look.highContrast ? look.c.text : look.c.controlStroke);
            if (!Lite()) {
              dc->PushAxisAlignedClip({0, h - 2, w, h}, D2D1_ANTIALIAS_MODE_ALIASED);  // the accent line follows the round corners
              Fill(dc, {0, 0, w, h}, radius, Accent());
              dc->PopAxisAlignedClip();
            }
          }), r.left, r.top);
  s_field.text = Paint(w, h, [](DC*) {});
  Place(parent, s_field.text, r.left, r.top);
  DWORD thick = 1;
  SystemParametersInfoW(SPI_GETCARETWIDTH, 0, &thick, 0);
  s_field.caret = g.comp.CreateSpriteVisual();
  s_field.caret.Size({std::max(1.f, std::round(thick * g.scale)) / g.scale, std::round(20 * textScale)});
  s_field.caret.Brush(g.comp.CreateColorBrush(WinColor(Lite() ? Accent() : look.c.text)));
  parent.Children().InsertAtTop(s_field.caret);
  s_field.back = g.hots.size();
  AddHot({r.left + 4, (r.top + r.bottom) / 2 - 16, r.left + 40, (r.top + r.bottom) / 2 + 16}, L"Back", kFind, 1, [] { SetView(View::Root); });
  s_field.clear = g.hots.size();
  const float cy = (r.top + r.bottom) / 2;
  Hot& cl = AddHot({r.right - 34, cy - 14, r.right - 6, cy + 14}, L"Clear search", kFind, 1, [] { SetWindowTextW(g.edit, L""); });
  cl.radius = 14;
  cl.off = true;
}

void ResizeField(D2D1_RECT_F r) {
  if (!s_field.text) return;
  const float oldW = s_field.r.right - s_field.r.left, newW = r.right - r.left, h = r.bottom - r.top;
  s_field.r = r;
  if (s_field.clear < g.hots.size()) {
    const float cy = (r.top + r.bottom) / 2;
    g.hots[s_field.clear].r = {r.right - 34, cy - 14, r.right - 6, cy + 14};
  }
  if (std::fabs(oldW - newW) > .5f) {
    auto parent = s_field.text.Parent().as<wuc::ContainerVisual>();
    Remove(s_field.text);
    s_field.text = Paint(newW, h, [](DC*) {});
    s_field.drawn.clear();
    if (parent) Place(parent, s_field.text, r.left, r.top);
    UpdateField();
  }
}

void DropControls() { HideTooltip(), s_field = {}, s_bar = s_drag = nullptr; }

static size_t Caret(DWORD a, DWORD b) { return g.selecting && b == g.selAnchor ? a : b; }  // the end of the selection the user is moving

void UpdateField() {
  if (!s_field.text) return;
  const bool back = g.view != View::Root && g.renaming < 0;
  const bool showClear = !g.query.empty() && g.renaming < 0 && Lite();
  g.hots[s_field.back].off = !back;
  if (s_field.clear < g.hots.size()) g.hots[s_field.clear].off = !showClear;
  wchar_t const* glyph = L"\xE721";
  if (g.renaming >= 0) glyph = L"\xE8AC";
  else if (back) glyph = L"\xE72B";
  else switch (ParsePrefix(g.query).prefix) {
      case Prefix::Run: glyph = L"\xE756"; break;
      case Prefix::Calc: glyph = L"\xE8EF"; break;
      case Prefix::Web: glyph = L"\xE774"; break;
      case Prefix::Files: glyph = L"\xE8B7"; break;
      case Prefix::Settings: glyph = L"\xE713"; break;
      case Prefix::None: break;
    }
  std::wstring_view text = Typed();
  wchar_t const* prompt = g.renaming >= 0 ? L"Folder name, then press Enter" : SearchPrompt();
  DWORD a = 0, b = 0;
  SendMessageW(g.edit, EM_GETSEL, WPARAM(&a), LPARAM(&b));
  a = std::min<DWORD>(a, DWORD(text.size())), b = std::min<DWORD>(b, DWORD(text.size()));
  const float caret = TextWidth(text.substr(0, Caret(a, b)), Type::Body), shift = std::min(0.f, FieldW() - 2 - caret);
  const std::wstring now = std::format(L"{}\n{}\n{}\n{} {} {} {}", glyph, text, prompt, a, b, a == b ? 0 : shift, showClear);
  if (now != s_field.drawn || shift != s_field.shift) {
    s_field.drawn = now, s_field.shift = shift;
    Repaint(s_field.text, [&](DC* dc) {
      const float w = s_field.r.right - s_field.r.left, h = s_field.r.bottom - s_field.r.top, x = FieldX(), line = 10 * textScale;
      Glyph(dc, glyph, 16, {gap::l, 0, gap::l + 16, h}, look.c.text2);
      if (showClear) Glyph(dc, L"\xE711", 11, {w - 34, 0, w - 6, h}, look.c.text2);
      if (text.empty()) return Text(dc, prompt, Type::Body, {x + 2, 0, x + FieldW(), h}, look.c.text2);
      dc->PushAxisAlignedClip({x, 0, x + FieldW(), h}, D2D1_ANTIALIAS_MODE_ALIASED);
      const D2D1_RECT_F all{x + shift, 0, x + shift + 10000, h};
      Text(dc, text, Type::Body, all, look.c.text);
      if (a != b) {
        const D2D1_RECT_F sel{x + shift + TextWidth(text.substr(0, a), Type::Body), h / 2 - line, x + shift + TextWidth(text.substr(0, b), Type::Body), h / 2 + line};
        Fill(dc, sel, 0, Accent());
        dc->PushAxisAlignedClip(sel, D2D1_ANTIALIAS_MODE_ALIASED);
        Text(dc, text, Type::Body, all, OnAccent());
        dc->PopAxisAlignedClip();
      }
      dc->PopAxisAlignedClip();
    });
  }
  s_field.caret.Offset(Snap(s_field.r.left + FieldX() + shift + caret, (s_field.r.top + s_field.r.bottom) / 2 - std::round(20 * textScale) / 2));
  s_field.lit = true;
  s_field.caret.IsVisible(!g.ring);  // the ring shows where the keyboard is instead
  s_field.since = GetTickCount64();
  const UINT blink = GetCaretBlinkTime();
  if (g.shown && blink && blink != INFINITE) SetTimer(g.hwnd, kTimerCaret, blink, nullptr);
}

void BlinkCaret() {
  DWORD timeout = 5000;
  SystemParametersInfoW(SPI_GETCARETTIMEOUT, 0, &timeout, 0);
  s_field.lit = !s_field.lit;
  if (timeout != INFINITE && GetTickCount64() - s_field.since > timeout) StopCaret(), s_field.lit = true;
  if (s_field.caret) s_field.caret.IsVisible(s_field.lit && !g.ring);
}

void StopCaret() { KillTimer(g.hwnd, kTimerCaret); }

D2D1_RECT_F FieldText() { return {s_field.r.left + FieldX() - 4, s_field.r.top, s_field.r.right - FieldClearW(), s_field.r.bottom}; }

size_t FieldChar(float x) { return TextCharAt(Typed(), Type::Body, x - s_field.r.left - FieldX() - s_field.shift); }

// ---- the element under the mouse or the keyboard

void BuildFocus() {
  g.hover.Build(g.back);
  g.ringOut.Build(g.front, look.c.focusOuter, kRadius + 3, 2);
  g.ringIn.Build(g.front, look.c.focusInner, kRadius + 1, 1);
  g.ringOut.v.Opacity(0), g.ringIn.v.Opacity(0);
}

// ---- lightweight Windows 11 tooltip in its own non-activating popup window

static struct {
  HWND hwnd{};
  wuc::Desktop::DesktopWindowTarget target{nullptr};
  std::wstring pendingText, shownText;
  D2D1_RECT_F anchor{};
} s_tip;

void HideTooltip() {
  KillTimer(g.hwnd, kTimerTip);
  s_tip.pendingText.clear();
  s_tip.shownText.clear();
  if (s_tip.target) s_tip.target.Root(nullptr);
  if (s_tip.hwnd) ShowWindow(s_tip.hwnd, SW_HIDE);
}

void DropTooltip() {
  HideTooltip();
  s_tip.target = nullptr;
  if (s_tip.hwnd) DestroyWindow(s_tip.hwnd), s_tip.hwnd = nullptr;
}

static void ScheduleTooltip(Focus f) {
  std::wstring tip;
  D2D1_RECT_F r{};
  if (f && !f.list && !g.ring && !MenuOpen() && size_t(f.i) < g.hots.size() && !g.hots[f.i].tooltip.empty()) {
    tip = g.hots[f.i].tooltip;
    r = g.hots[f.i].r;
  }
  if (tip.empty()) return HideTooltip();
  if (tip == s_tip.shownText || tip == s_tip.pendingText) return;
  HideTooltip();
  s_tip.pendingText = std::move(tip);
  s_tip.anchor = r;
  UINT hoverMs = 400;
  SystemParametersInfoW(SPI_GETMOUSEHOVERTIME, 0, &hoverMs, 0);
  SetTimer(g.hwnd, kTimerTip, std::clamp<UINT>(hoverMs, 250, 900), nullptr);
}

void TooltipTimer() {
  KillTimer(g.hwnd, kTimerTip);
  if (s_tip.pendingText.empty() || !g.shown || MenuOpen() || !g.comp) return;
  if (!s_tip.hwnd) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LiteStart.Tooltip";
    RegisterClassW(&wc);
    s_tip.hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                                 wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, g.hwnd, nullptr, wc.hInstance, nullptr);
    if (!s_tip.hwnd) return;
    DWM_WINDOW_CORNER_PREFERENCE round = DWMWCP_ROUND;
    DwmSetWindowAttribute(s_tip.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &round, sizeof round);
    namespace desktop = ABI::Windows::UI::Composition::Desktop;
    g.comp.as<desktop::ICompositorDesktopInterop>()->CreateDesktopWindowTarget(
        s_tip.hwnd, TRUE, reinterpret_cast<desktop::IDesktopWindowTarget**>(winrt::put_abi(s_tip.target)));
  }
  if (!s_tip.target) return;
  s_tip.shownText = s_tip.pendingText;
  const float tw = std::ceil(TextWidth(s_tip.shownText, Type::Caption)) + 16, th = std::round(28 * textScale);
  auto root = g.comp.CreateContainerVisual();
  root.Scale({g.scale, g.scale, 1});
  root.Size({tw, th});
  Place(root, Paint(tw, th, [tw, th, t = s_tip.shownText](DC* dc) {
          Fill(dc, {0, 0, tw, th}, kRadius, 0xFF000000 | look.c.flyout.solid);
          Outline(dc, {0, 0, tw, th}, kRadius, look.c.flyoutStroke);
          Text(dc, t, Type::Caption, {8, 0, tw - 8, th}, look.c.text, Align::Center);
        }), 0, 0);
  s_tip.target.Root(root);
  RECT win{};
  GetWindowRect(g.hwnd, &win);
  const int room = Room(), pw = std::lround(tw * g.scale), ph = std::lround(th * g.scale);
  const int ax = win.left + room + std::lround((s_tip.anchor.left + s_tip.anchor.right) * .5f * g.scale) - pw / 2;
  int ay = win.top + room + std::lround(s_tip.anchor.top * g.scale) - ph - std::lround(6 * g.scale);
  if (ay < g.work.top + 4) ay = win.top + room + std::lround(s_tip.anchor.bottom * g.scale) + std::lround(6 * g.scale);
  const int sx = std::clamp<int>(ax, g.work.left + 4, std::max<int>(g.work.left + 4, g.work.right - pw - 4));
  SetWindowPos(s_tip.hwnd, HWND_TOPMOST, sx, ay, pw, ph, SWP_SHOWWINDOW | SWP_NOACTIVATE);
}

bool Live(Hot const& h) {
  return !h.off && !h.disabled && (h.pages >> Visible() & 1);
}

bool Live(List const& l) { return l.page == Visible() && (!l.clip || l.clip.IsVisible()); }

Element const* Get(Focus f) {
  if (f.i < 0) return nullptr;
  if (f.list) return size_t(f.i) < f.list->rows.size() ? &f.list->rows[f.i] : nullptr;
  return size_t(f.i) < g.hots.size() ? &g.hots[f.i] : nullptr;
}

D2D1_RECT_F RectOf(Focus f) { return f.list ? f.list->Rect(f.i) : g.hots[f.i].r; }

Focus Under(float x, float y) {
  for (size_t i = g.hots.size(); i-- > 0;)  // the last added is on top: a menu's items first
    if (Live(g.hots[i]) && In(g.hots[i].r, x, y)) return {nullptr, int(i)};
  for (auto* l : g.lists)
    if (Live(*l) && l != s_bar)
      if (const int i = l->At(x, y); i >= 0) return {l, i};
  return {};
}

static Hover& HoverOf(Focus f) { return f.list ? f.list->hover : g.menu.v && size_t(f.i) >= g.menu.first ? g.menu.hover : g.hover; }

static void SetRing(bool on) {
  if (!on && !g.ring) return;  // every mouse move asks
  const bool was = std::exchange(g.ring, on && g.over);
  for (auto* p : {&g.ringOut, &g.ringIn}) Animate(p->v, L"Opacity", std::nullopt, g.ring ? 1.f : 0.f, kFade);
  if (was != g.ring) UpdateField();
  if (!g.ring) return;
  const auto r = Grow(RectOf(g.over), g.over.list ? 1.f : 3.f);
  g.ringOut.Put(r, was);
  g.ringIn.Put(Grow(r, -2), was);
  NotifyWinEvent(EVENT_OBJECT_FOCUS, g.hwnd, OBJID_CLIENT, AccessChild(g.over));
}

void SetOver(Focus f, bool ring) {
  if (!(f == g.over)) {
    if (g.over) HoverOf(g.over).Hide();
    g.over = f;
    if (f.list) f.list->hover.Show(Move(f.list->Rect(f.i), -f.list->view.left, f.list->scroll - f.list->view.top), ItemRadius());
    else if (f) HoverOf(f).Show(g.hots[f.i].r, g.hots[f.i].radius);
  }
  SetRing(ring);
  ScheduleTooltip(f);
}

void PressOver(bool down) {
  if (g.over) HoverOf(g.over).Press(down);
}

void OnMouse(float x, float y) {
  HoverBar(BarAt(x, y));
  SetOver(Under(x, y));
}

void UnderCursor() {
  POINT p;
  GetCursorPos(&p);
  if (WindowFromPoint(p) != g.hwnd) return SetOver({});
  ScreenToClient(g.hwnd, &p);
  OnMouse((p.x - Room()) / g.scale, (p.y - Room()) / g.scale);
}

void Activate() {
  Element const* e = Get(g.over);
  if (!e || !e->act) return;
  g.anchor = RectOf(g.over);
  auto act = e->act;  // the action may build the menu again
  act();
}

void Context(bool keyboard) {  // right-click, the Menu key or Shift+F10
  Element const* e = Get(g.over);
  if (!e || !e->menu) return;
  if (keyboard) g.anchor = RectOf(g.over);
  auto menu = e->menu;
  menu();
}

void Wheel(float notches) {
  if (MenuOpen()) return;
  POINT p;
  GetCursorPos(&p);
  ScreenToClient(g.hwnd, &p);
  const float x = (p.x - Room()) / g.scale, y = (p.y - Room()) / g.scale;
  List* l = nullptr;
  for (auto* each : g.lists)
    if (Live(*each) && (!l || In(each->view, x, y))) l = each;
  if (!l) return;
  UINT lines = 3;
  SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
  l->Scroll(l->scroll - notches * (lines == WHEEL_PAGESCROLL ? l->ViewH() : lines * RowH()));
  UnderCursor();
}

static void Reach(Focus f) {  // moves the keyboard focus
  if (f.list) f.list->Show(f.i);
  if (f.list && f.list->sel >= 0) f.list->Select(f.i);
  SetOver(f, true);
}

void Navigate(float dx, float dy) {
  D2D1_RECT_F from = g.menu.v ? Move(g.hots[g.menu.first].r, 0, -20) : D2D1_RECT_F{s_field.r.left, s_field.r.top, s_field.r.left + 80, s_field.r.bottom};
  if (g.over && (g.ring || g.menu.v)) from = RectOf(g.over);
  const float cx = (from.left + from.right) / 2, cy = (from.top + from.bottom) / 2;
  float best = FLT_MAX;
  Focus to;
  auto consider = [&](Focus f) {
    const auto r = RectOf(f);
    const float vx = (r.left + r.right) / 2 - cx, vy = (r.top + r.bottom) / 2 - cy;
    // Sideways, only what does not overlap counts as off the path, so a wide row is right below a narrow button above it.
    const float off = dx ? std::max({0.f, r.top - from.bottom, from.top - r.bottom}) : std::max({0.f, r.left - from.right, from.left - r.right});
    const float along = vx * dx + vy * dy, score = along + 4 * off + .1f * std::fabs(vx * dy - vy * dx);
    if (along > 1 && score < best) best = score, to = f;
  };
  for (size_t i = 0; i < g.hots.size(); ++i)
    if (Live(g.hots[i])) consider({nullptr, int(i)});
  for (auto* l : g.lists)
    if (Live(*l) && !(l == g.over.list && g.ring && dx))  // left and right leave a list
      for (size_t i = 0; i < l->rows.size(); ++i)
        if (!l->rows[i].rest) consider({l, int(i)});
  if (to) Reach(to);
  else if (!g.menu.v && dy < 0) SetOver({});  // back to the search box
}

void NextGroup(int dir) {
  if (g.menu.v) return Navigate(0, float(dir));
  std::map<int, Focus> groups{{0, {}}};  // the first element of each; the search box takes none
  for (size_t i = 0; i < g.hots.size(); ++i)
    if (Live(g.hots[i])) groups.try_emplace(g.hots[i].group, Focus{nullptr, int(i)});
  for (auto* l : g.lists)
    if (Live(*l) && l->Next(-1, 1) >= 0) groups.try_emplace(l->group, Focus{l, l->sel >= 0 ? l->sel : l->Next(-1, 1)});
  const int now = !g.ring ? 0 : g.over.list ? g.over.list->group : g.hots[g.over.i].group;
  auto it = groups.find(now);
  if (it == groups.end()) it = groups.begin();
  if (dir > 0) it = std::next(it) == groups.end() ? groups.begin() : std::next(it);
  else it = it == groups.begin() ? std::prev(groups.end()) : std::prev(it);
  it->second ? Reach(it->second) : SetOver({});
}
