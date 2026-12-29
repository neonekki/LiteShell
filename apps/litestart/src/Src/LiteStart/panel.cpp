// The panel: its material, border and shadow, its place on the screen, and how it opens and closes.
#include "ui.h"
#include <windows.graphics.effects.interop.h>
#include <winrt/Windows.Graphics.Effects.h>

namespace fx = winrt::Windows::Graphics::Effects;
namespace abi_fx = ABI::Windows::Graphics::Effects;
using Value = winrt::Windows::Foundation::IInspectable;
using winrt::Windows::Foundation::PropertyValue;

constexpr float kShadowRoom = 40;  // the shadow ends inside it: 8 down, and 2.7 times its blur of 12
constexpr float kEdge = 12;        // between the panel and the screen's or the taskbar's edge

static struct {
  wuc::ContainerVisual body{nullptr};
  wuc::RectangleClip clip{nullptr};
  wuc::SpriteVisual shadow{nullptr}, material{nullptr};
  wuc::ShapeVisual border{nullptr};
  wuc::CompositionRoundedRectangleGeometry edge{nullptr};
  float px = 1;  // the border's width: whole pixels
} v;

int Room() { return int(std::lround(kShadowRoom * g.scale)); }

// ---- the material

struct Effect : winrt::implements<Effect, fx::IGraphicsEffect, fx::IGraphicsEffectSource, abi_fx::IGraphicsEffectD2D1Interop> {
  GUID id;
  std::vector<Value> values;  // by the effect's property index
  std::vector<fx::IGraphicsEffectSource> sources;
  Effect(GUID const& id, std::vector<Value> values, std::vector<fx::IGraphicsEffectSource> sources)
      : id(id), values(std::move(values)), sources(std::move(sources)) {}
  winrt::hstring Name() { return {}; }
  void Name(winrt::hstring const&) {}
  HRESULT __stdcall GetEffectId(GUID* out) override { return *out = id, S_OK; }
  HRESULT __stdcall GetNamedPropertyMapping(LPCWSTR, UINT*, abi_fx::GRAPHICS_EFFECT_PROPERTY_MAPPING*) override { return E_INVALIDARG; }
  HRESULT __stdcall GetPropertyCount(UINT* n) override { return *n = UINT(values.size()), S_OK; }
  HRESULT __stdcall GetProperty(UINT i, ABI::Windows::Foundation::IPropertyValue** out) override {
    if (i >= values.size()) return E_BOUNDS;
    return winrt::copy_to_abi(values[i].as<winrt::Windows::Foundation::IPropertyValue>(), *reinterpret_cast<void**>(out)), S_OK;
  }
  HRESULT __stdcall GetSource(UINT i, abi_fx::IGraphicsEffectSource** out) override {
    if (i >= sources.size()) return E_BOUNDS;
    return winrt::copy_to_abi(sources[i], *reinterpret_cast<void**>(out)), S_OK;
  }
  HRESULT __stdcall GetSourceCount(UINT* n) override { return *n = UINT(sources.size()), S_OK; }
};

static fx::IGraphicsEffectSource Flood(unsigned rgb, float opacity) {
  const float c[4] = {(rgb >> 16 & 255) / 255.f, (rgb >> 8 & 255) / 255.f, (rgb & 255) / 255.f, opacity};
  return winrt::make<Effect>(CLSID_D2D1Flood, std::vector{PropertyValue::CreateSingleArray(c)}, std::vector<fx::IGraphicsEffectSource>{});
}

static fx::IGraphicsEffectSource Mix(GUID const& id, UINT32 mode, fx::IGraphicsEffectSource const& below, fx::IGraphicsEffectSource const& above) {
  return winrt::make<Effect>(id, std::vector{PropertyValue::CreateUInt32(mode)}, std::vector{below, above});
}

// WinUI's acrylic: the first blend gives the backdrop the tint's brightness, which keeps text readable over any window,
// and the second its color. Direct2D's COLOR and LUMINOSITY do the opposite of their names, as WinUI's source notes.
static wuc::CompositionBrush Backdrop(wuc::CompositionBrush const& behind, unsigned tint, float opacity, float luminosity) {
  const auto lit = Mix(CLSID_D2D1Blend, D2D1_BLEND_MODE_COLOR, wuc::CompositionEffectSourceParameter(L"behind"), Flood(tint, luminosity));
  const auto tinted = Mix(CLSID_D2D1Blend, D2D1_BLEND_MODE_LUMINOSITY, lit, Flood(tint, opacity));
  auto brush = g.comp.CreateEffectFactory(tinted.as<fx::IGraphicsEffect>()).CreateBrush();
  brush.SetSourceParameter(L"behind", behind);
  return brush;
}

float PanelRadius() {
  if (!Lite()) return kPanelRadius;
  if (Bar()) return g.set.compact ? 12.f : 14.f;
  return g.set.compact ? 28.f : 34.f;
}

float ItemRadius() {
  if (!Lite()) return kRadius;
  return Bar() ? 10.f : 12.f;
}

static wuc::CompositionBrush MaterialBrush() {
  LiteMaterial const& m = look.c.panel;
  const int kind = Material();
  if (!look.transparency || kind == 3) return g.comp.CreateColorBrush(WinColor(0xFF000000 | (Lite() && !look.light && !look.oled ? 0x141416u : m.solid)));
  if (kind == 0) {
    // Lite dark acrylic uses a deep smoked-glass tint (honoring blur_strength via m.luminosity) instead of WinUI's greyer tint.
    const unsigned tint = Lite() && !look.light && !look.highContrast ? (look.oled ? 0x000000u : 0x0E0E10u) : m.tint;
    const float op = Lite() && !look.light && !look.highContrast ? std::min(m.tintOpacity, .30f) : m.tintOpacity;
    return Backdrop(g.comp.CreateHostBackdropBrush(), tint, op, m.luminosity);
  }
  // Mica is the blurred wallpaper with Windows' own two numbers for it; Mica Alt keeps more of the wallpaper's color.
  const float brightness = look.oled ? m.luminosity : 1;  // full would leave OLED black without any wallpaper
  if (auto c = g.comp.try_as<wuc::ICompositorWithBlurredWallpaperBackdropBrush>())
    if (wuc::CompositionBrush wallpaper = c.TryCreateBlurredWallpaperBackdropBrush())
      return Backdrop(wallpaper, m.tint, kind == 2 ? 0 : look.light ? .5f : .8f, brightness);
  return g.comp.CreateColorBrush(WinColor(0xFF000000 | m.solid));
}

// ---- the shadow

// Two shadows as Windows gives its flyouts: a wide one from above and a tight one. Drawn once for a small panel, then stretched
// between its corners.
static wuc::CompositionBrush ShadowBrush() {
  constexpr float inner = 40;  // past here an edge no longer feels its corner
  const float s = g.scale, box = 2 * inner + 1, rad = PanelRadius();
  const int n = int(std::ceil((2 * kShadowRoom + box) * s)), inset = int(std::ceil((kShadowRoom + inner) * s));
  static struct {
    float scale = 0, rad = 0;
    bool light = false;
    int n = 0;
    std::vector<uint32_t> px;
  } cache;
  if (cache.n != n || cache.scale != s || cache.rad != rad || cache.light != look.light) {
    const float key = look.light ? .16f : .32f, tight = look.light ? .10f : .24f;
    auto soft = [](float d, float sigma) { return .5f * std::erfc(d / (sigma * 1.41421f)); };  // d outside a blurred edge
    auto span = [&](float at, float sigma) { return soft(-at, sigma) - soft(box - at, sigma); };
    std::vector<float> across(n), down(n);
    for (int i = 0; i < n; ++i) {
      const float at = (i + .5f) / s - kShadowRoom;
      across[i] = span(at, 12), down[i] = span(at - 8, 12);
    }
    cache.px.resize(size_t(n) * n);
    for (int y = 0; y < n; ++y)
      for (int x = 0; x < n; ++x) {
        const float qx = std::fabs((x + .5f) / s - kShadowRoom - box / 2) - box / 2 + rad,
                    qy = std::fabs((y + .5f) / s - kShadowRoom - box / 2 - 1) - box / 2 + rad;
        const float d = std::hypot(std::max(qx, 0.f), std::max(qy, 0.f)) + std::min(std::max(qx, qy), 0.f) - rad;
        const float a = key * across[x] * down[y], b = d < 6 ? tight * soft(d, 2) : 0;
        cache.px[size_t(y) * n + x] = uint32_t((a + b - a * b) * 255 + .5f) << 24;
      }
    cache.scale = s, cache.rad = rad, cache.light = look.light, cache.n = n;
  }
  auto tile = Pixels(n, n, cache.px);
  tile.Stretch(wuc::CompositionStretch::Fill);
  auto grid = g.comp.CreateNineGridBrush();
  grid.Source(tile);
  grid.SetInsets(float(inset));
  grid.SetInsetScales(1 / s);
  grid.IsCenterHollow(true);  // the panel covers it
  return grid;
}

// ---- building it

static wuc::ContainerVisual Layer(wuc::ContainerVisual const& parent) {
  auto c = g.comp.CreateContainerVisual();
  c.Size({W, H});
  parent.Children().InsertAtTop(c);
  return c;
}

void BuildPanel() {
  v.px = std::max(1.f, std::round(g.scale)) / g.scale;
  g.root = g.comp.CreateContainerVisual();  // the DPI scale lives here, so everything below moves in DIPs
  g.root.Scale({g.scale, g.scale, 1});
  g.root.Offset({float(Room()), float(Room()), 0});
  g.slide = Layer(g.root);

  v.shadow = g.comp.CreateSpriteVisual();
  v.shadow.Offset({-kShadowRoom, -kShadowRoom, 0});
  v.shadow.Brush(ShadowBrush());
  v.shadow.IsVisible(!look.highContrast);
  g.slide.Children().InsertAtTop(v.shadow);

  const float rad = PanelRadius();
  v.body = Layer(g.slide);
  v.clip = g.comp.CreateRectangleClip();
  v.clip.TopLeftRadius({rad, rad}), v.clip.TopRightRadius({rad, rad});
  v.clip.BottomLeftRadius({rad, rad}), v.clip.BottomRightRadius({rad, rad});
  v.body.Clip(v.clip);
  v.material = g.comp.CreateSpriteVisual();
  v.material.Brush(MaterialBrush());
  v.body.Children().InsertAtTop(v.material);
  g.back = Layer(v.body);
  g.panel = Layer(v.body);
  for (auto& page : g.pages) page = Layer(g.panel);

  v.border = g.comp.CreateShapeVisual();
  v.edge = g.comp.CreateRoundedRectangleGeometry();
  v.edge.Offset({v.px / 2, v.px / 2});
  v.edge.CornerRadius({rad - v.px / 2, rad - v.px / 2});
  auto line = g.comp.CreateSpriteShape(v.edge);
  const unsigned stroke = Lite() && !look.highContrast ? Fade(look.c.panelStroke, .5f) : look.c.panelStroke;
  line.StrokeBrush(g.comp.CreateColorBrush(WinColor(stroke)));
  line.StrokeThickness(v.px);
  v.border.Shapes().Append(line);
  g.slide.Children().InsertAtTop(v.border);
  g.front = Layer(g.slide);
  SizePanel(H, false);
  g.target.Root(g.root);
}

void DropPanel() { v = {}; }

void SizePanel(float w, float h, bool slide) {
  const bool grows = w > W || h > H;
  W = w, H = h;
  auto to = [&](wuc::CompositionObject const& o, wchar_t const* prop, auto value) {
    using T = decltype(value);
    slide ? Animate(o, prop, std::optional<T>{}, value, kMove) : SetNow(o, prop, value);
  };
  if (!slide || grows) Fit();  // the window makes room first, and follows when the panel has shrunk
  Play([&] {
    to(v.clip, L"Right", W);
    to(v.clip, L"Bottom", H);
    to(v.shadow, L"Size", float2{W + 2 * kShadowRoom, H + 2 * kShadowRoom});
    to(v.material, L"Size", float2{W, H});
    to(v.border, L"Size", float2{W, H});
    to(v.edge, L"Size", float2{W - v.px, H - v.px});
    for (auto const& layer : {g.slide, v.body, g.back, g.panel, g.front, g.pages[0], g.pages[1]})
      if (layer) layer.Size({W, H});
  }, [slide, grows] {
    if (slide && !grows && g.shown) Fit();
  });
}

// Classic: above the taskbar, centered or at the left like its buttons. Bar: centered, a fixed distance from the top.
void Fit() {
  if (!g.shown) return;
  const RECT& wa = g.work;
  const int w = std::lround(W * g.scale), h = std::lround(H * g.scale), edge = std::lround(kEdge * g.scale), room = Room();
  const int x = Classic() && g.left ? wa.left + edge : (wa.left + wa.right - w) / 2;
  const int y = Classic() ? wa.bottom - edge - h : std::min<int>(wa.top + (wa.bottom - wa.top) * 18 / 100, wa.bottom - edge - h);
  // Classic's window ends at the taskbar, which it slides up from.
  SetWindowPos(g.hwnd, HWND_TOPMOST, x - room, y - room, w + 2 * room, room + h + (Classic() ? edge : room), SWP_SHOWWINDOW | SWP_NOACTIVATE);
}

// ---- opening and closing

static float3 Away() { return {0, Classic() ? H + kEdge : gap::s, 0}; }

void Enter(bool reopening) {  // reopening: from where the closing panel is
  auto from = [&](auto value) { return reopening ? std::nullopt : std::optional(value); };
  Animate(g.slide, L"Offset", from(Away()), float3{0, 0, 0}, Classic() ? kOpen : kEnter);
  Animate(g.slide, L"Opacity", from(0.f), 1.f, kFade);
}

void Leave(std::function<void()> done) {
  Play([] {
    Animate(g.slide, L"Offset", std::nullopt, Away(), kLeave);
    Animate(g.slide, L"Opacity", std::nullopt, 0.f, kLeave);
  }, std::move(done));
}
