// Drawing: Direct2D and DirectWrite into Windows.UI.Composition surfaces, the look and the text styles.
#include "ui.h"
#include <d2d1helper.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <windows.ui.composition.interop.h>

using namespace winrt;
namespace abi = ABI::Windows::UI::Composition;

LiteLook look{};
float textScale = 1;

static com_ptr<ID2D1Factory1> g_d2d;
static com_ptr<IDWriteFactory> g_dw;
static com_ptr<IWICImagingFactory> g_wic;
static com_ptr<IDXGIDevice3> g_dxgi;
static wuc::CompositionGraphicsDevice g_device{nullptr};
static std::map<std::tuple<int, int, bool>, com_ptr<IDWriteTextFormat>> g_formats;

bool LoadLook() {
  LiteLook now;
  memset(&now, 0, sizeof now);  // compared as bytes below
  LiteLookLoad(LITE_MODE_SYSTEM, &now);
  const float scale = std::clamp(LiteRegDword(L"Software\\Microsoft\\Accessibility", L"TextScaleFactor", 100) / 100.f, 1.f, 2.25f);
  if (!memcmp(&now, &look, sizeof now) && scale == textScale) return false;
  if (scale != textScale) g_formats.clear();
  memcpy(&look, &now, sizeof now);
  textScale = scale;
  return true;
}

void GfxInit() {
  if (g_d2d) return;
  check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, g_d2d.put_void()));
  check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(g_dw.put())));
  g_wic = create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
}

void GfxTrim() {
  if (g_dxgi) g_dxgi->Trim();
}

void GfxRelease() {
  if (g_dxgi) g_dxgi->Trim();
  g_dxgi = nullptr;
  g_device = nullptr;
  g_formats.clear();
}

static wuc::CompositionGraphicsDevice const& Device() {
  if (g_device) return g_device;
  com_ptr<ID3D11Device> d3d;
  // WARP draws the small 2D surfaces on the CPU; the GPU driver stays out of the process (measured: 99 to 62 MB private,
  // 65 to 30 threads). The material and animation still run on the GPU in DWM.
  for (auto type : {D3D_DRIVER_TYPE_WARP, D3D_DRIVER_TYPE_HARDWARE})
    if (SUCCEEDED(D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, d3d.put(), nullptr, nullptr))) break;
  if (!d3d) throw_hresult(DXGI_ERROR_UNSUPPORTED);
  g_dxgi = d3d.try_as<IDXGIDevice3>();
  com_ptr<ID2D1Device> dev;
  check_hresult(g_d2d->CreateDevice(d3d.as<IDXGIDevice>().get(), dev.put()));
  check_hresult(g.comp.as<abi::ICompositorInterop>()->CreateGraphicsDevice(dev.get(), reinterpret_cast<abi::ICompositionGraphicsDevice**>(put_abi(g_device))));
  return g_device;
}

static wuc::CompositionSurfaceBrush Surface(float w, float h) {
  using namespace winrt::Windows::Graphics::DirectX;
  auto brush = g.comp.CreateSurfaceBrush(Device().CreateDrawingSurface({w, h}, DirectXPixelFormat::B8G8R8A8UIntNormalized, DirectXAlphaMode::Premultiplied));
  brush.Stretch(wuc::CompositionStretch::None);
  brush.HorizontalAlignmentRatio(0);
  brush.VerticalAlignmentRatio(0);
  return brush;
}

// A lost device throws here; the window procedure then builds everything once more (Recover in window.cpp).
static void DrawInto(wuc::CompositionSurfaceBrush const& brush, float scale, Draw const& draw) {
  auto surface = brush.Surface().as<wuc::CompositionDrawingSurface>();
  auto interop = surface.as<abi::ICompositionDrawingSurfaceInterop>();
  com_ptr<DC> dc;
  POINT off{};
  check_hresult(interop->BeginDraw(nullptr, __uuidof(DC), dc.put_void(), &off));
  auto size = surface.Size();
  dc->SetDpi(96 * scale, 96 * scale);
  dc->SetTransform(D2D1::Matrix3x2F::Translation(off.x / scale, off.y / scale));
  dc->PushAxisAlignedClip({0, 0, size.Width / scale, size.Height / scale}, D2D1_ANTIALIAS_MODE_ALIASED);
  dc->Clear({0, 0, 0, 0});
  dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);  // ClearType needs an opaque background
  draw(dc.get());
  dc->PopAxisAlignedClip();
  check_hresult(interop->EndDraw());
}

wuc::SpriteVisual Paint(float w, float h, Draw const& draw) {
  // Visuals are laid out in DIPs under a parent scaled by g.scale, so map 1 surface pixel to 1 screen pixel.
  auto brush = Surface(std::max(1.f, std::ceil(w * g.scale)), std::max(1.f, std::ceil(h * g.scale)));
  brush.Scale({1 / g.scale, 1 / g.scale});
  auto sprite = g.comp.CreateSpriteVisual();
  sprite.Size({w, h});
  sprite.Brush(brush);
  DrawInto(brush, g.scale, draw);
  return sprite;
}

void Repaint(wuc::SpriteVisual const& sprite, Draw const& draw) { DrawInto(sprite.Brush().as<wuc::CompositionSurfaceBrush>(), g.scale, draw); }

wuc::CompositionSurfaceBrush Pixels(int w, int h, std::vector<uint32_t> const& bgra) {
  auto brush = Surface(float(w), float(h));
  DrawInto(brush, 1, [&](DC* dc) {
    com_ptr<ID2D1Bitmap1> bmp;
    const D2D1_BITMAP_PROPERTIES1 p{{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96};
    check_hresult(dc->CreateBitmap({UINT32(w), UINT32(h)}, bgra.data(), UINT32(w) * 4, p, bmp.put()));
    dc->DrawBitmap(bmp.get(), D2D1_RECT_F{0, 0, float(w), float(h)}, 1, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, nullptr, nullptr);
  });
  return brush;
}

// ---- shapes and colors

winrt::Windows::UI::Color WinColor(unsigned argb) { return {BYTE(argb >> 24), BYTE(argb >> 16), BYTE(argb >> 8), BYTE(argb)}; }

unsigned Fade(unsigned argb, float opacity) { return unsigned((argb >> 24) * opacity + .5f) << 24 | (argb & 0xFFFFFF); }

static com_ptr<ID2D1SolidColorBrush> Solid(DC* dc, unsigned argb) {
  com_ptr<ID2D1SolidColorBrush> brush;
  check_hresult(dc->CreateSolidColorBrush(D2D1::ColorF(argb & 0xFFFFFF, (argb >> 24) / 255.f), brush.put()));
  return brush;
}

void Outline(DC* dc, D2D1_RECT_F r, float radius, unsigned argb, float width) {
  const float h = width / 2;
  dc->DrawRoundedRectangle({Grow(r, -h), radius - h, radius - h}, Solid(dc, argb).get(), width);
}

void Fill(DC* dc, D2D1_RECT_F r, float radius, unsigned argb) {
  if (radius > 0) dc->FillRoundedRectangle({r, radius, radius}, Solid(dc, argb).get());
  else dc->FillRectangle(r, Solid(dc, argb).get());
}

// ---- text

struct TextStyle {
  wchar_t const* family;
  float size, line;
  DWRITE_FONT_WEIGHT weight;
};
static constexpr TextStyle kTextStyles[] = {{L"Segoe UI Variable Small", 12, 16, DWRITE_FONT_WEIGHT_NORMAL},
                                    {L"Segoe UI Variable Text", 14, 20, DWRITE_FONT_WEIGHT_NORMAL},
                                    {L"Segoe UI Variable Text", 14, 20, DWRITE_FONT_WEIGHT_SEMI_BOLD},
                                    {L"Segoe UI Variable Display", 20, 28, DWRITE_FONT_WEIGHT_SEMI_BOLD},
                                    {L"Segoe UI Variable Display", 28, 36, DWRITE_FONT_WEIGHT_SEMI_BOLD},
                                    {L"Consolas", 12, 16, DWRITE_FONT_WEIGHT_NORMAL}};

static com_ptr<IDWriteTextFormat> NewFormat(wchar_t const* family, DWRITE_FONT_WEIGHT weight, float size) {
  wchar_t locale[LOCALE_NAME_MAX_LENGTH] = L"en-us";
  GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);
  com_ptr<IDWriteTextFormat> fmt;
  check_hresult(g_dw->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, locale, fmt.put()));
  return fmt;
}

static IDWriteTextFormat* Format(Type type, bool wrap = false) {
  auto& fmt = g_formats[{int(type), 0, wrap}];
  if (!fmt) {
    TextStyle const& s = kTextStyles[int(type)];
    fmt = NewFormat(s.family, s.weight, s.size * textScale);
    fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_EMERGENCY_BREAK : DWRITE_WORD_WRAPPING_NO_WRAP);
    fmt->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (wrap) {
      fmt->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, s.line * textScale, s.line * textScale * .79f);
    } else {
      com_ptr<IDWriteInlineObject> ellipsis;
      g_dw->CreateEllipsisTrimmingSign(fmt.get(), ellipsis.put());
      DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
      fmt->SetTrimming(&trim, ellipsis.get());
    }
  }
  return fmt.get();
}

void Text(DC* dc, std::wstring_view s, Type type, D2D1_RECT_F r, unsigned argb, Align align) {
  auto fmt = Format(type);
  fmt->SetTextAlignment(align == Align::Left ? DWRITE_TEXT_ALIGNMENT_LEADING : align == Align::Center ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING);
  dc->DrawTextW(s.data(), UINT32(s.size()), fmt, r, Solid(dc, argb).get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

void TextWrap(DC* dc, std::wstring_view s, Type type, D2D1_RECT_F r, unsigned argb) {
  dc->DrawTextW(s.data(), UINT32(s.size()), Format(type, true), r, Solid(dc, argb).get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

static com_ptr<IDWriteTextLayout> Layout(std::wstring_view s, Type type, float w, float h) {
  com_ptr<IDWriteTextLayout> layout;
  check_hresult(g_dw->CreateTextLayout(s.data(), UINT32(s.size()), Format(type), w, h, layout.put()));
  layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);  // Text() leaves the shared format at any alignment
  return layout;
}

void TextHit(DC* dc, std::wstring_view s, Type type, D2D1_RECT_F r, unsigned argb, size_t hit, size_t hitLen) {
  auto layout = Layout(s, type, std::max(0.f, r.right - r.left), r.bottom - r.top);
  if (hitLen) layout->SetFontWeight(Lite() ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_SEMI_BOLD, {UINT32(hit), UINT32(hitLen)});
  dc->DrawTextLayout({r.left, r.top}, layout.get(), Solid(dc, argb).get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

void Glyph(DC* dc, wchar_t const* glyph, float size, D2D1_RECT_F r, unsigned argb) {
  auto& fmt = g_formats[{-1, int(size * 10), false}];
  if (!fmt) {
    fmt = NewFormat(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, size);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
  }
  dc->DrawTextW(glyph, UINT32(wcslen(glyph)), fmt.get(), r, Solid(dc, argb).get());
}

float TextWidth(std::wstring_view s, Type type) {
  DWRITE_TEXT_METRICS m{};
  Layout(s, type, 10000, 100)->GetMetrics(&m);
  return m.widthIncludingTrailingWhitespace;
}

size_t TextCharAt(std::wstring_view s, Type type, float x) {
  BOOL trailing = FALSE, inside = FALSE;
  DWRITE_HIT_TEST_METRICS m{};
  Layout(s, type, 10000, 100)->HitTestPoint(x, 0, &trailing, &inside, &m);
  return std::min(s.size(), size_t(m.textPosition + (trailing ? m.length : 0)));
}

// ---- pictures and icons

void Image(DC* dc, IWICBitmapSource* bmp, D2D1_RECT_F r) {
  com_ptr<ID2D1Bitmap1> b;
  if (bmp && SUCCEEDED(dc->CreateBitmapFromWicBitmap(bmp, nullptr, b.put())))
    dc->DrawBitmap(b.get(), r, 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
}

void ImageContain(DC* dc, IWICBitmapSource* bmp, D2D1_RECT_F r) {
  UINT w = 0, h = 0;
  if (!bmp || FAILED(bmp->GetSize(&w, &h)) || !w || !h) return;
  const float rw = r.right - r.left, rh = r.bottom - r.top;
  if (rw <= 0 || rh <= 0) return;
  const float scale = std::min(rw / float(w), rh / float(h));
  const float dw = float(w) * scale, dh = float(h) * scale;
  const float x = r.left + (rw - dw) / 2.f, y = r.top + (rh - dh) / 2.f;
  Image(dc, bmp, {x, y, x + dw, y + dh});
}

uint32_t Dominant(uint32_t const* px, size_t n) {
  struct { float w, r, g, b; } bins[12]{};  // by hue, so a two-color icon gives one of its colors, not their gray average
  for (size_t i = 0; i < n; ++i) {
    const float a = float(px[i] >> 24);
    if (a < 128) continue;
    const float r = ((px[i] >> 16) & 255) / a, g = ((px[i] >> 8) & 255) / a, b = (px[i] & 255) / a;
    const float hi = std::max({r, g, b}), span = hi - std::min({r, g, b});
    if (span < .15f) continue;
    const float hue = hi == r ? (g - b) / span + 6 : hi == g ? (b - r) / span + 2 : (r - g) / span + 4;  // sixths of the wheel
    auto& bin = bins[int(hue * 2) % 12];
    bin.w += span, bin.r += r * span, bin.g += g * span, bin.b += b * span;
  }
  auto const& top = *std::max_element(std::begin(bins), std::end(bins), [](auto const& x, auto const& y) { return x.w < y.w; });
  if (top.w <= n * .01f) return 0;
  auto byte = [&](float v) { return uint32_t(std::lround(std::min(1.f, v / top.w) * 255)); };
  return byte(top.r) << 16 | byte(top.g) << 8 | byte(top.b);
}

void CircleImage(DC* dc, IWICBitmapSource* bmp, D2D1_RECT_F r) {
  com_ptr<ID2D1Bitmap1> b;
  com_ptr<ID2D1BitmapBrush> brush;
  if (!bmp || FAILED(dc->CreateBitmapFromWicBitmap(bmp, nullptr, b.put())) || FAILED(dc->CreateBitmapBrush(b.get(), brush.put())))
    return;
  auto size = b->GetSize();
  brush->SetTransform(D2D1::Matrix3x2F::Scale((r.right - r.left) / size.width, (r.bottom - r.top) / size.height) *
                      D2D1::Matrix3x2F::Translation(r.left, r.top));
  dc->FillEllipse({{(r.left + r.right) / 2, (r.top + r.bottom) / 2}, (r.right - r.left) / 2, (r.bottom - r.top) / 2}, brush.get());
}

static Bitmap ToPbgra(IWICImagingFactory* wic, IWICBitmapSource* src) {
  com_ptr<IWICBitmapSource> conv;
  com_ptr<IWICBitmap> out;
  if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, src, conv.put())) ||
      FAILED(wic->CreateBitmapFromSource(conv.get(), WICBitmapCacheOnLoad, out.put())))
    return nullptr;
  return out;
}

// Asked for a size above an old icon's largest (often 48), Windows returns that icon inside a bordered square, which shows as a
// box around it. Such a result has a solid top row; a real icon almost never does.
static bool Framed(HBITMAP hbm) {
  DIBSECTION ds{};
  if (GetObjectW(hbm, sizeof ds, &ds) == sizeof ds && ds.dsBm.bmBits && ds.dsBm.bmBitsPixel == 32 && ds.dsBm.bmWidth >= 8 && ds.dsBm.bmHeight != 0) {
    const int w = ds.dsBm.bmWidth, h = std::abs(ds.dsBm.bmHeight);
    const BYTE* bits = static_cast<const BYTE*>(ds.dsBm.bmBits);
    const DWORD* row = reinterpret_cast<const DWORD*>(ds.dsBmih.biHeight > 0 ? bits + size_t(h - 1) * ds.dsBm.bmWidthBytes : bits);
    return std::all_of(row, row + w, [](DWORD p) { return p >> 24 != 0; });
  }
  BITMAP bm{};
  if (!GetObjectW(hbm, sizeof bm, &bm) || bm.bmBitsPixel != 32 || bm.bmWidth < 8) return false;
  BITMAPINFO bi{{sizeof(BITMAPINFOHEADER), bm.bmWidth, -bm.bmHeight, 1, 32, BI_RGB}};
  std::vector<DWORD> top(bm.bmWidth);
  HDC dc = GetDC(nullptr);
  const int got = GetDIBits(dc, hbm, 0, 1, top.data(), &bi, DIB_RGB_COLORS);
  ReleaseDC(nullptr, dc);
  return got == 1 && std::all_of(top.begin(), top.end(), [](DWORD p) { return p >> 24 != 0; });
}

Bitmap IconOf(IWICImagingFactory* wic, IShellItem* item, int px) {
  com_ptr<IShellItemImageFactory> factory;
  HBITMAP hbm{};
  if (FAILED(item->QueryInterface(factory.put()))) return nullptr;
  int prev = 0;
  for (int size : {px, 48, 32}) {  // a framed icon: the largest real size, which Direct2D scales up when drawing
    if (size > px || size == prev) continue;
    prev = size;
    if (FAILED(factory->GetImage({size, size}, SIIGBF_ICONONLY, &hbm))) return nullptr;
    if (size == 32 || !Framed(hbm)) break;
    DeleteObject(hbm);
    hbm = nullptr;
  }
  com_ptr<IWICBitmap> wb;
  // IShellItemImageFactory returns straight-alpha 32bpp DIBs; WICBitmapUseAlpha lets ToPbgra premultiply edges cleanly.
  HRESULT hr = wic->CreateBitmapFromHBITMAP(hbm, nullptr, WICBitmapUseAlpha, wb.put());
  DeleteObject(hbm);
  return SUCCEEDED(hr) ? ToPbgra(wic, wb.get()) : nullptr;
}

Bitmap LoadImageFile(std::wstring const& path) {
  com_ptr<IWICBitmapDecoder> dec;
  com_ptr<IWICBitmapFrameDecode> frame;
  if (FAILED(g_wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.put())) ||
      FAILED(dec->GetFrame(0, frame.put())))
    return nullptr;
  return ToPbgra(g_wic.get(), frame.get());
}

Bitmap LoadImageThumb(std::wstring const& path, int maxPx) {
  auto wic = create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  com_ptr<IWICBitmapDecoder> dec;
  com_ptr<IWICBitmapFrameDecode> frame;
  if (!wic || FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.put())) ||
      FAILED(dec->GetFrame(0, frame.put())))
    return nullptr;
  UINT w = 0, h = 0;
  if (FAILED(frame->GetSize(&w, &h)) || !w || !h) return nullptr;
  com_ptr<IWICBitmapSource> src = frame;
  if (int(std::max(w, h)) > maxPx && maxPx > 0) {
    const float k = float(maxPx) / float(std::max(w, h));
    com_ptr<IWICBitmapScaler> scaler;
    if (SUCCEEDED(wic->CreateBitmapScaler(scaler.put())) &&
        SUCCEEDED(scaler->Initialize(frame.get(), std::max(1u, UINT(std::lround(w * k))), std::max(1u, UINT(std::lround(h * k))), WICBitmapInterpolationModeFant)))
      src = scaler;
  }
  return ToPbgra(wic.get(), src.get());
}
