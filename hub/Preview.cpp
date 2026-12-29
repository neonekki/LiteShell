// Everything here is placed in the pixels of a real desktop at 100%: a 48 px taskbar, a 664 px menu, 8 px corners.
// Each picture scales its stage down, so the proportions are the real ones.
#include "pch.h"
#include "Preview.h"
#include "Cards.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <wincodec.h>
#include <winrt/Microsoft.UI.Composition.h>
#include <winrt/Microsoft.UI.Xaml.Hosting.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.UI.Text.h>

#pragma comment(lib, "windowscodecs")

using namespace winrt;
using namespace Microsoft::UI::Composition;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media;
using Microsoft::UI::Xaml::Automation::AutomationProperties;
using Microsoft::UI::Xaml::Hosting::ElementCompositionPreview;
using Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap;
using Windows::Foundation::IInspectable;
using Windows::Foundation::Rect;
using Windows::Foundation::Numerics::float2;
using Windows::Foundation::Numerics::float3;
namespace Shapes = Microsoft::UI::Xaml::Shapes;

namespace {

// ---- motion

struct Motion { int ms; float x1, y1, x2, y2; };   // no time: it lands at once

constexpr Motion kAtOnce{};
constexpr Motion kFade{ 83, 0, 0, 1, 1 };
constexpr Motion kMove{ 167, .55f, .55f, 0, 1 };
constexpr Motion kEnter{ 250, 0, 0, 0, 1 };

Visual VisualOf(UIElement const& e) { return ElementCompositionPreview::GetElementVisual(e); }

void Animate(CompositionObject const& o, wchar_t const* property, float to, Motion const& m)
{
    const auto c = o.Compositor();
    const auto k = c.CreateScalarKeyFrameAnimation();
    k.InsertKeyFrame(1.f, to, c.CreateCubicBezierEasingFunction({ m.x1, m.y1 }, { m.x2, m.y2 }));
    k.Duration(std::chrono::milliseconds(m.ms));
    o.StartAnimation(property, k);
}

void Fade(UIElement const& e, float to, Motion const& m)
{
    if (m.ms) Animate(VisualOf(e), L"Opacity", to, m);
    else VisualOf(e).Opacity(to);
}

void Slide(UIElement const& e, float y, Motion const& m)
{
    ElementCompositionPreview::SetIsTranslationEnabled(e, true);
    if (m.ms) Animate(VisualOf(e), L"Translation.Y", y, m);
    else VisualOf(e).Properties().InsertVector3(L"Translation", { 0, y, 0 });
}

// Puts fresh over what host shows, then takes the old away.
void SwapIn(Canvas const& host, UIElement const& fresh, Motion const& m)
{
    const auto all = host.Children();
    if (!m.ms) {
        all.Clear();
    } else {
        while (all.Size() > 1) all.RemoveAt(0);
    }
    all.Append(fresh);
    if (all.Size() == 1) return;
    const auto batch = VisualOf(fresh).Compositor().CreateScopedBatch(CompositionBatchTypes::Animation);
    Fade(fresh, 0, kAtOnce);
    Fade(fresh, 1, m);
    batch.End();
    batch.Completed([all, fresh](IInspectable const&, CompositionBatchCompletedEventArgs const&) {
        uint32_t i = 0;
        if (all.IndexOf(fresh, i))
            while (i--) all.RemoveAt(0);
    });
}

// ---- the wallpaper, and what the materials make of it

constexpr int kWallW = 640, kWallH = 360, kSoft = 4, kSoftW = kWallW / kSoft, kSoftH = kWallH / kSoft;

struct Recipe {              // acrylic or mica over the wallpaper; both numbers at 1 make a solid color
    unsigned tint;
    float opacity, luminosity;
    bool wide = false;       // mica blurs much more
    bool operator==(Recipe const&) const = default;
};

float3 Channels(unsigned rgb) { return float3(float(rgb >> 16 & 255), float(rgb >> 8 & 255), float(rgb & 255)) / 255.f; }
float Brightness(float3 const& c) { return dot(c, float3(.3f, .59f, .11f)); }

// c with the brightness l: the blend behind Windows' acrylic and mica.
float3 WithBrightness(float3 c, float l)
{
    const float3 grey(l);
    c += float3(l - Brightness(c));
    const float lo = std::min({ c.x, c.y, c.z }), hi = std::max({ c.x, c.y, c.z });
    if (lo < 0) c = grey + (c - grey) * (l / (l - lo));
    if (hi > 1) c = grey + (c - grey) * ((1 - l) / (hi - l));
    return c;
}

// Three box blurs, close to a Gaussian.
void Blur(std::vector<float3>& px, int radius)
{
    float3 line[kSoftW];
    const auto pass = [&](float3* p, int n, int step) {
        float3 sum(0);
        for (int i = -radius; i <= radius; ++i) sum += p[std::clamp(i, 0, n - 1) * step];
        for (int i = 0; i < n; ++i) {
            line[i] = sum / float(2 * radius + 1);
            sum += p[std::min(i + radius + 1, n - 1) * step] - p[std::max(i - radius, 0) * step];
        }
        for (int i = 0; i < n; ++i) p[i * step] = line[i];
    };
    for (int k = 0; k < 3; ++k) {
        for (int y = 0; y < kSoftH; ++y) pass(&px[size_t(y) * kSoftW], kSoftW, 1);
        for (int x = 0; x < kSoftW; ++x) pass(&px[x], kSoftH, kSoftW);
    }
}

// The picture at 640 x 360, filled and cropped as Windows does by default; the desktop color when it cannot be read.
// shortcut: Fit, Center, Tile and Span are drawn as Fill, until someone misses them
std::vector<unsigned> ReadWallpaper(std::wstring const& path, unsigned background)
{
    std::vector<unsigned> px(kWallW * kWallH, background);
    if (path.empty()) return px;
    struct ComGuard {
        bool init;
        ComGuard() : init(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
        ~ComGuard() { if (init) CoUninitialize(); }
    } com;
    const auto f = try_create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    com_ptr<IWICBitmapDecoder> decoder;
    com_ptr<IWICBitmapFrameDecode> frame;
    com_ptr<IWICBitmapScaler> scaler;
    com_ptr<IWICFormatConverter> bgra;
    UINT w = 0, h = 0;
    if (!f || FAILED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, decoder.put())) ||
        FAILED(decoder->GetFrame(0, frame.put())) || FAILED(frame->GetSize(&w, &h)) || !w || !h ||
        FAILED(f->CreateBitmapScaler(scaler.put())) || FAILED(f->CreateFormatConverter(bgra.put())))
        return px;
    const double s = std::max(double(kWallW) / w, double(kWallH) / h);
    const UINT sw = std::max(UINT(kWallW), UINT(std::lround(w * s))), sh = std::max(UINT(kWallH), UINT(std::lround(h * s)));
    const WICRect crop{ INT(sw - kWallW) / 2, INT(sh - kWallH) / 2, kWallW, kWallH };
    std::vector<unsigned> read(px.size());
    if (FAILED(scaler->Initialize(frame.get(), sw, sh, WICBitmapInterpolationModeFant)) ||
        FAILED(bgra->Initialize(scaler.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) ||
        FAILED(bgra->CopyPixels(&crop, kWallW * 4, UINT(read.size() * 4), reinterpret_cast<BYTE*>(read.data()))))
        return px;
    return read;
}

struct Wallpaper {
    WriteableBitmap sharp{ kWallW, kWallH };
    std::vector<float3> soft;       // blurred (radius 3); empty until the file is read
    std::vector<float3> softWide;   // precomputed Mica blur (radius 12)
    std::vector<std::pair<Recipe, weak_ref<WriteableBitmap>>> made;
    std::wstring stamp;             // which file, and when it last changed
    ULONGLONG lastCheck = 0;

    // The bitmaps are handed out at once and filled when the file is read.
    WriteableBitmap Through(Recipe const& r)
    {
        std::erase_if(made, [](auto const& m) { return !m.second.get(); });
        for (auto const& m : made)
            if (m.first == r)
                if (auto b = m.second.get()) return b;
        WriteableBitmap b{ kSoftW, kSoftH };
        made.emplace_back(r, b);
        Fill(r, b);
        return b;
    }

    void Fill(Recipe const& r, WriteableBitmap const& b) const
    {
        auto const& src = r.wide ? softWide : soft;
        if (src.empty()) return;
        const float3 tint = Channels(r.tint);
        BYTE* out = b.PixelBuffer().data();
        for (float3 c : src) {
            c = lerp(c, WithBrightness(c, Brightness(tint)), r.luminosity);
            c = lerp(c, WithBrightness(tint, Brightness(c)), r.opacity);
            for (float v : { c.z, c.y, c.x, 1.f }) *out++ = BYTE(std::clamp(v, 0.f, 1.f) * 255 + .5f);
        }
        b.Invalidate();
    }

    void Show(std::vector<unsigned> const& px)
    {
        memcpy(sharp.PixelBuffer().data(), px.data(), px.size() * 4);
        sharp.Invalidate();
        soft.assign(kSoftW * kSoftH, float3(0));
        for (int y = 0; y < kWallH; ++y)
            for (int x = 0; x < kWallW; ++x)
                soft[size_t(y / kSoft) * kSoftW + x / kSoft] += Channels(px[size_t(y) * kWallW + x]) / float(kSoft * kSoft);
        Blur(soft, 3);
        softWide = soft;
        Blur(softWide, 12);
        for (auto const& m : made)
            if (auto b = m.second.get()) Fill(m.first, b);
    }

    void Refresh(bool force = false);
};

// Never destroyed: XAML is gone before static objects are.
Wallpaper& Wall()
{
    static auto& wall = *new Wallpaper;
    return wall;
}

fire_and_forget LoadWallpaper(std::wstring path, unsigned background, std::wstring stamp)
{
    const auto ui = Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
    co_await resume_background();
    auto px = ReadWallpaper(path, background);
    ui.TryEnqueue([px = std::move(px), stamp] { if (Wall().stamp == stamp) Wall().Show(px); });
}

// Reads the file again when Windows shows another one. Throttled unless forced.
void Wallpaper::Refresh(bool force)
{
    const ULONGLONG nowMs = GetTickCount64();
    if (!force && lastCheck && nowMs - lastCheck < 3000) return;
    lastCheck = nowMs;
    wchar_t set[MAX_PATH] = {}, shown[MAX_PATH] = {};
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, set, 0);
    // Windows keeps a copy of what it shows, also for a slideshow or Spotlight.
    ExpandEnvironmentStringsW(L"%APPDATA%\\Microsoft\\Windows\\Themes\\TranscodedWallpaper", shown, MAX_PATH);
    WIN32_FILE_ATTRIBUTE_DATA d{};
    const bool copied = GetFileAttributesExW(shown, GetFileExInfoStandard, &d);
    const COLORREF back = GetSysColor(COLOR_DESKTOP);
    const std::wstring now = std::wstring(set) + L"|" + std::to_wstring(d.ftLastWriteTime.dwLowDateTime) + L"|" + std::to_wstring(back);
    if (now == stamp) return;
    stamp = now;
    LoadWallpaper(!*set || !copied ? set : shown, 0xFF000000 | GetRValue(back) << 16 | GetGValue(back) << 8 | GetBValue(back), stamp);
}

// ---- looks

// Windows' own surfaces know nothing of OLED black.
LiteLook WindowsLook(LiteLook l)
{
    if (!l.oled) return l;
    l.oled = false;
    l.light = LiteWindowsLight(LITE_MODE_SYSTEM);
    l.c = l.light ? kLiteLight : kLiteDark;
    return l;
}

Recipe Material(std::wstring const& name, LiteLook const& l, LiteMaterial const& m)
{
    if (!l.transparency || name == L"solid") return { m.solid, 1, 1 };
    // LiteStart's numbers: full luminosity would leave OLED black without any wallpaper.
    if (name == L"mica" || name == L"mica_alt") return { m.tint, name == L"mica_alt" ? 0.f : l.light ? .5f : .8f, l.oled ? m.luminosity : 1.f, true };
    return { m.tint, m.tintOpacity, m.luminosity };
}

unsigned Opaque(unsigned rgb) { return 0xFF000000 | rgb; }

// ---- drawing

struct Stage {
    double w, h;     // in desktop pixels
    double scale;    // to the picture's
    Rect wall;       // where the wallpaper lies
    bool words;      // false: names are bars, at a size nobody could read
    double Px() const { return 1 / scale; }
};

Windows::UI::Color ColorOfArgb(unsigned argb)
{
    return Windows::UI::ColorHelper::FromArgb(BYTE(argb >> 24), BYTE(argb >> 16), BYTE(argb >> 8), BYTE(argb));
}

SolidColorBrush Solid(unsigned argb)
{
    // Never destroyed: XAML is gone before static objects are.
    static auto& cache = *new std::unordered_map<unsigned, SolidColorBrush>();
    if (auto it = cache.find(argb); it != cache.end()) return it->second;
    if (cache.size() > 192) cache.clear();
    return cache.emplace(argb, SolidColorBrush{ ColorOfArgb(argb) }).first->second;
}

enum App { Logo, Files, Web, Terminal, Music, Design, Notes, Chat, Budget, Calendar, Weather, Folder };

wchar_t const* const kNames[] = { L"Start", L"Files", L"Browser", L"Terminal", L"Music", L"Design", L"Notes", L"Chat", L"Budget", L"Calendar", L"Weather", L"Folder" };

// The only fixed colors: made-up app icons, from rounded rectangles in a 24 x 24 box. top runs into bottom.
struct IconPart { App app; float x, y, w, h, r; unsigned top, bottom; float turn; };
constexpr IconPart kIcons[] = {
    { Logo, 2, 2, 9.4f, 9.4f, 1, 0xFF7FD6FF, 0xFF4DB8F7 }, { Logo, 12.6f, 2, 9.4f, 9.4f, 1, 0xFF6CCBFF, 0xFF3CA9F2 },
    { Logo, 2, 12.6f, 9.4f, 9.4f, 1, 0xFF55BEFA, 0xFF2B97E8 }, { Logo, 12.6f, 12.6f, 9.4f, 9.4f, 1, 0xFF44B2F6, 0xFF1C86DE },
    { Files, 2, 3.5f, 10, 8, 2, 0xFFE9A23B, 0xFFE9A23B }, { Files, 2, 6, 20, 13, 2.2f, 0xFFF0B24A, 0xFFE9A23B },
    { Files, 2, 9, 20, 11.5f, 2.2f, 0xFFFFDC7C, 0xFFFABF3E },
    { Web, 2, 2, 20, 20, 10, 0xFF2BD4C0, 0xFF1668C7 }, { Web, 6.5f, 3, 14.5f, 14.5f, 7.25f, 0xFF7BE8D3, 0x003AB6E8 },
    { Terminal, 2, 3, 20, 18, 4, 0xFF5B6270, 0xFF2A2F3A }, { Terminal, 5.6f, 8.6f, 5.4f, 1.8f, .9f, 0xFFFFFFFF, 0xFFFFFFFF, 42 },
    { Terminal, 5.6f, 11.9f, 5.4f, 1.8f, .9f, 0xFFFFFFFF, 0xFFFFFFFF, -42 }, { Terminal, 12, 14.4f, 6, 1.8f, .9f, 0xFFFFFFFF, 0xFFFFFFFF },
    { Music, 2, 2, 20, 20, 5.5f, 0xFFFF7D92, 0xFFD6336C }, { Music, 6.4f, 9.5f, 2.2f, 5, 1.1f, 0xFFFFFFFF, 0xFFFFFFFF },
    { Music, 10.9f, 6.5f, 2.2f, 11, 1.1f, 0xFFFFFFFF, 0xFFFFFFFF }, { Music, 15.4f, 8.5f, 2.2f, 7, 1.1f, 0xFFFFFFFF, 0xFFFFFFFF },
    { Design, 2, 2, 14, 14, 7, 0xFFFFA35C, 0xFFF2604C }, { Design, 9, 9, 13, 13, 3.4f, 0xF08F7BFF, 0xF05B45DD },
    { Notes, 4, 2, 16, 20, 3.4f, 0xFF66B4FF, 0xFF2A6BE0 }, { Notes, 7.6f, 7, 8.8f, 1.8f, .9f, 0xFFFFFFFF, 0xFFFFFFFF },
    { Notes, 7.6f, 11.1f, 8.8f, 1.8f, .9f, 0xFFFFFFFF, 0xFFFFFFFF }, { Notes, 7.6f, 15.2f, 5.4f, 1.8f, .9f, 0xFFFFFFFF, 0xFFFFFFFF },
    { Chat, 4.6f, 13, 7, 7, 1.6f, 0xFF7B4CE0, 0xFF7B4CE0, 20 }, { Chat, 2, 3, 20, 15.5f, 7.2f, 0xFFB48BFA, 0xFF7B4CE0 },
    { Chat, 6.5f, 9.6f, 2.4f, 2.4f, 1.2f, 0xFFFFFFFF, 0xFFFFFFFF }, { Chat, 10.8f, 9.6f, 2.4f, 2.4f, 1.2f, 0xFFFFFFFF, 0xFFFFFFFF },
    { Chat, 15.1f, 9.6f, 2.4f, 2.4f, 1.2f, 0xFFFFFFFF, 0xFFFFFFFF },
    { Budget, 2.5f, 2.5f, 19, 19, 4, 0xFF4BD38A, 0xFF128A57 }, { Budget, 6.6f, 12, 2.4f, 5.5f, 1, 0xFFFFFFFF, 0xFFFFFFFF },
    { Budget, 10.8f, 6.5f, 2.4f, 11, 1, 0xFFFFFFFF, 0xFFFFFFFF }, { Budget, 15, 9.5f, 2.4f, 8, 1, 0xFFFFFFFF, 0xFFFFFFFF },
    { Calendar, 2.5f, 3, 19, 18.5f, 4, 0xFFF4F7FB, 0xFFC3CFE0 }, { Calendar, 2.5f, 3, 19, 6.5f, 3, 0xFFFF7A6B, 0xFFE54B4B },
    { Calendar, 6.4f, 12.4f, 3, 3, 1, 0xFF7F8FA6, 0xFF7F8FA6 }, { Calendar, 10.5f, 12.4f, 3, 3, 1, 0xFF7F8FA6, 0xFF7F8FA6 },
    { Calendar, 14.6f, 12.4f, 3, 3, 1, 0xFFE54B4B, 0xFFE54B4B },
    { Weather, 3, 2.5f, 13, 13, 6.5f, 0xFFFFE071, 0xFFFFAE2B }, { Weather, 10.5f, 8.5f, 9, 9, 4.5f, 0xFFF4F8FD, 0xFFD5E1EF },
    { Weather, 6.5f, 12, 16, 8, 4, 0xFFE9F0F8, 0xFFA9BDD6 },
    { Folder, 2, 3.5f, 10, 8, 2, 0xFF3E8FD8, 0xFF3E8FD8 }, { Folder, 2, 6, 20, 13, 2.2f, 0xFF4B9DE4, 0xFF3E8FD8 },
    { Folder, 2, 9, 20, 11.5f, 2.2f, 0xFF9AD4FF, 0xFF5DB1F2 },
};
constexpr unsigned kMarker = 0xFFFF3B30;   // LiteSnip's first pen color

struct Ink {
    Canvas to;
    LiteColors c;
    double px;
    bool words;

    template <class T> T Put(T const& e, double x, double y) const
    {
        Canvas::SetLeft(e, x);
        Canvas::SetTop(e, y);
        to.Children().Append(e);
        return e;
    }

    Shapes::Rectangle Box(double x, double y, double w, double h, double r, unsigned fill, unsigned stroke = 0) const
    {
        Shapes::Rectangle b;
        b.Width(w);
        b.Height(h);
        b.RadiusX(r);
        b.RadiusY(r);
        if (fill) b.Fill(Solid(fill));
        if (stroke) {
            b.Stroke(Solid(stroke));
            b.StrokeThickness(px);
        }
        return Put(b, x, y);
    }

    // cy is the middle of the line. align: 0 starts at x, .5 is centered on it, 1 ends there.
    TextBlock Text(double x, double cy, std::wstring_view s, double size, unsigned argb, double align = 0, bool bold = false, bool glyph = false) const
    {
        TextBlock t;
        t.Text(hstring(s));
        t.FontSize(size);
        t.IsTextScaleFactorEnabled(false);
        t.Foreground(Solid(argb));
        if (bold) t.FontWeight({ 600 });
        if (glyph) t.FontFamily(Media::FontFamily(L"Segoe Fluent Icons"));
        AutomationProperties::SetAccessibilityView(t, Automation::Peers::AccessibilityView::Raw);
        double width = 0;
        if (align) {
            width = 400;
            t.Width(width);
            t.TextAlignment(align == 1 ? TextAlignment::Right : TextAlignment::Center);
        }
        return Put(t, x - width * align, cy - size * (glyph ? .5 : .665));
    }

    void Glyph(double cx, double cy, wchar_t g, double size, unsigned argb) const { Text(cx, cy, { &g, 1 }, size, argb, .5, false, true); }

    // A name: text where it can be read, else a bar as long as the text.
    void Name(double x, double cy, std::wstring_view s, double size, unsigned argb, double align = 0, bool bold = false) const
    {
        if (words) {
            Text(x, cy, s, size, argb, align, bold);
            return;
        }
        const double w = double(s.size()) * size * .5, h = size * .5;
        Box(x - w * align, cy - h / 2, w, h, h / 2, argb & 0xFFFFFF | unsigned((argb >> 24) * .55) << 24);
    }

    void Icon(App app, double x, double y, double size) const
    {
        const double k = size / 24;
        for (auto const& p : kIcons) {
            if (p.app != app) continue;
            const auto b = Box(x + p.x * k, y + p.y * k, p.w * k, p.h * k, p.r * k, p.top);
            if (p.top != p.bottom) {
                LinearGradientBrush g;
                g.StartPoint({ .3f, 0 });
                g.EndPoint({ .7f, 1 });
                for (int i = 0; i < 2; ++i) {
                    GradientStop s;
                    s.Color(ColorOfArgb(i ? p.bottom : p.top));
                    s.Offset(i);
                    g.GradientStops().Append(s);
                }
                b.Fill(g);
            }
            if (p.turn) {
                RotateTransform t;
                t.Angle(p.turn);
                b.RenderTransformOrigin({ .5f, .5f });
                b.RenderTransform(t);
            }
        }
    }
};

Image Wallpapered(WriteableBitmap const& source, Rect const& r)
{
    Image i;
    i.Source(source);
    i.Stretch(Stretch::Fill);
    i.Width(r.Width);
    i.Height(r.Height);
    AutomationProperties::SetAccessibilityView(i, Automation::Peers::AccessibilityView::Raw);
    Canvas::SetLeft(i, r.X);
    Canvas::SetTop(i, r.Y);
    return i;
}

// Everything of e outside a rectangle with round corners is cut away. It starts empty.
RectangleClip ClipOf(UIElement const& e, float round)
{
    const auto v = VisualOf(e);
    const auto clip = v.Compositor().CreateRectangleClip(0, 0, 0, 0, float2(round), float2(round), float2(round), float2(round));
    v.Clip(clip);
    return clip;
}

void Shape(RectangleClip const& c, double l, double t, double r, double b, Motion const& m)
{
    if (m.ms) {
        Animate(c, L"Left", float(l), m);
        Animate(c, L"Top", float(t), m);
        Animate(c, L"Right", float(r), m);
        Animate(c, L"Bottom", float(b), m);
        return;
    }
    c.Left(float(l));
    c.Top(float(t));
    c.Right(float(r));
    c.Bottom(float(b));
}

constexpr float kRound = 8;

// A piece of material: the treated wallpaper seen through a rounded window, over a slightly larger one that is its edge.
struct Plate {
    Canvas line, fill;
    RectangleClip outer{ nullptr }, inner{ nullptr };

    Plate(Stage const& s, SolidColorBrush const& edge, float round = kRound)
    {
        Ink{ line, {}, 1, false }.Box(-16, -16, s.w + 32, s.h + 32, 0, 0).Fill(edge);
        outer = ClipOf(line, round + float(s.Px()));
        inner = ClipOf(fill, round);
        line.IsHitTestVisible(false);
        fill.IsHitTestVisible(false);
    }

    void Place(double l, double t, double r, double b, double px, Motion const& m) const
    {
        Shape(outer, l - px, t - px, r + px, b + px, m);
        Shape(inner, l, t, r, b, m);
    }
};

struct Part {
    Canvas content;
    Rect at{};
};

constexpr double kQuiet = .55;   // what is on a part that is switched off

// A menu or a bar with rounded corners. What is drawn on the returned Ink starts at its corner.
Ink Sheet(Stage const& s, Part const& part, LiteLook const& l, Recipe const& material, unsigned edge, bool on, float round = kRound)
{
    const Rect r = part.at;
    Ink d{ part.content, l.c, s.Px(), s.words };
    if (!l.highContrast) {
        Border shadow;
        shadow.Width(r.Width);
        shadow.Height(r.Height);
        shadow.CornerRadius({ round, round, round, round });
        shadow.Background(Solid(Opaque(l.c.panel.solid)));
        shadow.Shadow(ThemeShadow());
        shadow.Translation({ 0, 0, 48 });
        d.Put(shadow, 0, 0);
    }
    const Plate p(s, Solid(edge), round);
    p.fill.Children().Append(Wallpapered(Wall().Through(material), s.wall));
    p.Place(r.X, r.Y, r.X + r.Width, r.Y + r.Height, s.Px(), kAtOnce);
    d.Put(p.line, -r.X, -r.Y);
    d.Put(p.fill, -r.X, -r.Y);
    if (on) return d;
    d.to = Canvas();
    d.to.Opacity(kQuiet);
    part.content.Children().Append(d.to);
    return d;
}

// LiteStart's highlight: an outline in a contrast theme, so the text on it can stay as it is.
void Highlight(Ink const& d, LiteLook const& l, double x, double y, double w, double h)
{
    d.Box(x, y, w, h, 4, l.highContrast ? 0 : l.c.hover, l.highContrast ? Opaque(l.accent) : 0);
}

// Text on a highlight elsewhere: a contrast theme fills those with its accent.
unsigned OnHover(LiteLook const& l) { return l.highContrast ? Opaque(l.onAccent) : l.c.text; }

// ---- Start

constexpr float kClassicW = 664, kClassicH = 720, kLiteClassicW = 480, kLiteClassicH = 560, kBarW = 640, kBarH = 152, kLiteBarH = 188,
                kWindowsW = 640, kWindowsH = 726;

bool StartIsLite(PreviewState const& s) { return s.startStyle != L"win11"; }

Rect StartSize(PreviewState const& s)
{
    if (!s.startOn) return { 0, 0, kWindowsW, kWindowsH };
    if (s.startLayout == L"bar") return { 0, 0, kBarW, StartIsLite(s) ? kLiteBarH : kBarH };
    if (StartIsLite(s)) return s.startCompact ? Rect{ 0, 0, 450, 500 } : Rect{ 0, 0, kLiteClassicW, kLiteClassicH };
    return { 0, 0, kClassicW, kClassicH };
}

std::wstring UserName()
{
    wchar_t name[64] = L"You";
    GetEnvironmentVariableW(L"USERNAME", name, _countof(name));
    return name;
}

void Footer(Ink const& d, unsigned accent, unsigned onAccent, double w, double h)
{
    const double y = h - 32;
    d.Box(0, h - 64, w, d.px, 0, d.c.divider);
    d.Box(24, y - 16, 32, 32, 16, Opaque(accent));
    d.Glyph(40, y, L'\xEA8C', 16, Opaque(onAccent));
    d.Name(68, y, UserName(), 14, d.c.text);
    d.Glyph(w - 44, y, L'\xE7E8', 16, d.c.text);
}

void DrawClassic(Ink const& d, LiteLook const& l, bool compact)
{
    const double row = compact ? 32 : 40, icon = compact ? 20 : 24, h = kClassicH, listEnd = h - 80;
    d.Box(24, 24, kClassicW - 48, 40, 20, d.c.field, l.highContrast ? d.c.text : d.c.controlStroke);
    RectangleGeometry low;   // the accent line follows the round corners
    low.Rect({ 0, 38, kClassicW - 48, 2 });
    d.Box(24, 24, kClassicW - 48, 40, 20, Opaque(l.accent)).Clip(low);
    d.Glyph(48, 44, L'\xE721', 16, d.c.text2);
    d.Name(70, 44, L"Search for apps, settings, and files", 14, d.c.text2);

    d.Box(24, 80, 392, listEnd - 80, 8, d.c.layer, d.c.cardStroke);
    double y = 84;
    const auto header = [&](wchar_t const* s) {
        d.Name(40, y + 20, s, 14, d.c.text, 0, true);
        y += 36;
    };
    bool selected = true;
    const auto app = [&](App a) {
        if (y + row > listEnd - 4) return;
        if (selected) {
            Highlight(d, l, 28, y + 2, 384, row - 4);
            d.Box(28, y + row / 2 - 8, 3, 16, 1.5, Opaque(l.accent));
        }
        d.Icon(a, 40, y + row / 2 - icon / 2, icon);
        d.Name(52 + icon, y + row / 2, kNames[a], 14, d.c.text);
        selected = false;
        y += row;
    };
    header(L"Pinned");
    for (App a : { Files, Web, Terminal, Music, Design }) app(a);
    header(L"Most used");
    for (App a : { Notes, Chat }) app(a);
    header(L"All");
    for (App a : { Budget, Calendar, Chat, Design, Files, Music, Notes }) app(a);

    y = 80;
    const auto place = [&](wchar_t const* s, wchar_t glyph) {
        if (glyph) d.Glyph(454, y + row / 2, glyph, 18, d.c.text);
        else d.Icon(Folder, 444, y + row / 2 - 10, 20);
        d.Name(476, y + row / 2, s, 14, d.c.text);
        y += row;
    };
    for (auto s : { L"Documents", L"Downloads", L"Pictures", L"Music", L"Videos" }) place(s, 0);
    y += 8;
    d.Box(440, y, 200, d.px, 0, d.c.divider);
    y += 8;
    place(L"This PC", L'\xE7F4');
    place(L"Control Panel", L'\xE713');
    place(L"Run", L'\xE756');

    Footer(d, l.accent, l.onAccent, kClassicW, h);
    d.Glyph(kClassicW - 88, h - 32, L'\xE713', 16, d.c.text);
}

void DrawBar(Ink const& d, LiteLook const& l)
{
    d.Glyph(32, 28, L'\xE721', 16, d.c.text2);
    d.Name(54, 28, L"Search apps, files, settings, and commands", 14, d.c.text2);
    d.Glyph(kBarW - 32, 28, L'\xE712', 16, d.c.text);
    d.Box(0, 56, kBarW, d.px, 0, d.c.divider);
    Highlight(d, l, 20, 64, 96, 80);
    double x = 20;
    for (App a : { Files, Web, Terminal, Notes, Music, Design }) {
        d.Icon(a, x + 32, 76, 32);
        d.Name(x + 48, 126, kNames[a], 12, d.c.text, .5);
        x += 100.8;
    }
}

// The menu Windows shows while LiteStart is off.
void DrawWindowsStart(Ink const& d, LiteLook const& l)
{
    d.Box(32, 32, kWindowsW - 64, 36, 18, d.c.field, d.c.controlEdge);
    d.Glyph(52, 50, L'\xE721', 14, d.c.text2);
    d.Name(72, 50, L"Search for apps, settings, and documents", 14, d.c.text2);
    d.Name(56, 104, L"Pinned", 14, d.c.text, 0, true);
    int i = 0;
    for (App a : { Files, Web, Notes, Music, Chat, Calendar, Terminal, Design, Budget, Weather, Folder, Files, Music, Notes, Web, Budget, Chat, Design }) {
        const double cx = 32 + 96 * (i % 6 + .5), y = 136 + 88 * (i / 6);
        d.Icon(a, cx - 16, y, 32);
        d.Name(cx, y + 48, kNames[a], 12, d.c.text, .5);
        ++i;
    }
    d.Name(56, 434, L"Recommended", 14, d.c.text, 0, true);
    i = 0;
    for (App a : { Notes, Budget, Design, Files, Notes, Budget }) {
        const double x = 56 + 272 * (i % 2), y = 464 + 60 * (i / 2);
        d.Icon(a, x, y, 32);
        d.Name(x + 44, y + 7, L"Summer trip notes", 12, d.c.text);
        d.Name(x + 44, y + 25, L"Yesterday", 12, d.c.text2);
        ++i;
    }
    Footer(d, l.accent, l.onAccent, kWindowsW, kWindowsH);
}

void DrawLiteClassic(Ink const& d, LiteLook const& l, bool compact)
{
    const double w = compact ? 450 : kLiteClassicW, h = compact ? 500 : kLiteClassicH;
    const double pad = compact ? 12 : 16, foot = compact ? 38 : 42, row = compact ? 32 : 40, icon = compact ? 20 : 24;
    const double lw = compact ? 252 : 272, footY = h - pad - foot, bottom = footY - (compact ? 8 : 10);
    // Left direct list
    double y = pad;
    bool selected = true;
    const auto app = [&](App a) {
        if (y + row > bottom - row - 12) return;
        if (selected) {
            d.Box(pad + 4, y + 2, lw - 8, row - 4, 8, l.highContrast ? 0 : d.c.hover, l.highContrast ? Opaque(l.accent) : 0);
            d.Box(pad + 8, y + row / 2 - 2, 4, 4, 2, Opaque(l.accent));
        }
        d.Icon(a, pad + 16, y + row / 2 - icon / 2, icon);
        d.Name(pad + 28 + icon, y + row / 2, kNames[a], 14, d.c.text);
        selected = false;
        y += row;
    };
    for (App a : { Files, Web, Terminal, Music, Design, Notes }) app(a);
    d.Box(pad + 10, y + 5, lw - 20, d.px, 0, d.c.divider);
    y += 11;
    for (App a : { Chat, Budget, Calendar }) app(a);
    // All apps row
    const double allY = bottom - row;
    d.Box(pad + 10, allY - 5, lw - 20, d.px, 0, d.c.divider);
    d.Box(pad + 12, allY + row / 2 - 12, 24, 24, 6, d.c.card);
    d.Glyph(pad + 24, allY + row / 2, L'\xE71D', 13, d.c.text);
    d.Name(pad + 48, allY + row / 2, L"All apps", 14, d.c.text);
    d.Glyph(pad + lw - 18, allY + row / 2, L'\xE76C', 10, d.c.text2);

    // Right column: avatar + Places card
    const double sx = pad + lw + 12, sw = w - pad - sx;
    d.Box(sx + 3, pad + 3, 36, 36, 18, Opaque(l.accent));
    d.Glyph(sx + 21, pad + 21, L'\xEA8C', 16, Opaque(l.onAccent));
    d.Name(sx + 49, pad + 21, UserName(), 14, d.c.text, 0, true);
    const double cardTop = pad + 50, cardH = bottom - cardTop;
    d.Box(sx, cardTop, sw, cardH, 16, d.c.layer, l.highContrast ? d.c.text : 0);
    static constexpr struct { wchar_t g; wchar_t const* n; } kP[] = {
        { L'\xE8A5', L"Documents" }, { L'\xE896', L"Downloads" }, { L'\xE91B', L"Pictures" }, { L'\xEC4F', L"Music" },
        { L'\xE714', L"Videos" }, { L'\xE977', L"This PC" }, { L'\xE713', L"Settings" }, { L'\xE756', L"Run..." },
    };
    const double pitch = (cardH - 12) / std::size(kP);
    for (size_t i = 0; i < std::size(kP); ++i) {
        const double py = cardTop + 6 + i * pitch + pitch / 2;
        d.Glyph(sx + 22, py, kP[i].g, 15, d.c.text);
        d.Name(sx + 40, py, kP[i].n, 14, d.c.text);
    }

    // Bottom pill search bar + Settings & Power icons
    const double fieldW = w - 2 * pad - 90;
    d.Box(pad, footY, fieldW, foot, foot / 2, d.c.layer, l.highContrast ? d.c.text : 0);
    d.Glyph(pad + 22, footY + foot / 2, L'\xE721', 15, d.c.text2);
    d.Name(pad + 42, footY + foot / 2, L"Search apps, settings and files", 14, d.c.text2);
    d.Glyph(w - pad - 60, footY + foot / 2, L'\xE713', 16, d.c.text);
    d.Glyph(w - pad - 20, footY + foot / 2, L'\xE7E8', 16, d.c.text);
}

void DrawLiteBar(Ink const& d, LiteLook const& l)
{
    d.Glyph(28, 27, L'\xE721', 16, d.c.text2);
    d.Name(52, 27, L"Search apps, settings and files", 14, d.c.text2);
    d.Glyph(kBarW - 64, 27, L'\xE713', 16, d.c.text);
    d.Glyph(kBarW - 26, 27, L'\xE7E8', 16, d.c.text);
    d.Box(0, 54, kBarW, d.px, 0, d.c.divider);
    // Clean single-column results preview (selected top row with accent dot + Enter badge + two clean rows)
    d.Box(12, 62, kBarW - 24, 44, 8, l.highContrast ? 0 : d.c.hover, l.highContrast ? Opaque(l.accent) : 0);
    d.Box(16, 82, 4, 4, 2, Opaque(l.accent));
    d.Icon(Terminal, 26, 70, 28);
    d.Name(64, 84, L"Terminal", 14, d.c.text, 0, true);
    d.Box(kBarW - 44, 73, 24, 22, 5, d.c.card, d.c.controlStroke);
    d.Name(kBarW - 32, 84, L"\x21B5", 12, d.c.text, .5);
    d.Icon(Files, 28, 114, 22);
    d.Name(64, 125, L"Files", 14, d.c.text);
    d.Name(kBarW - 22, 125, L"App", 12, d.c.text2, 1);
    d.Icon(Web, 28, 152, 22);
    d.Name(64, 163, L"Browser", 14, d.c.text);
    d.Name(kBarW - 22, 163, L"App", 12, d.c.text2, 1);
}

Part DrawStart(Stage const& s, PreviewState const& state, double x, double y)
{
    const LiteLook l = state.startOn ? state.system : WindowsLook(state.system);
    Part part;
    part.at = StartSize(state);
    part.at.X = float(x);
    part.at.Y = float(y);
    const Ink d = Sheet(s, part, l, Material(state.startOn ? state.startMaterial : L"acrylic", l, l.c.panel), l.c.panelStroke, state.startOn);
    if (!state.startOn) DrawWindowsStart(d, l);
    else if (state.startLayout == L"bar") StartIsLite(state) ? DrawLiteBar(d, l) : DrawBar(d, l);
    else StartIsLite(state) ? DrawLiteClassic(d, l, state.startCompact) : DrawClassic(d, l, state.startCompact);
    return part;
}

// ---- the taskbar

bool Floats(PreviewState const& s) { return s.barShape == L"floating" || s.barShape == L"islands"; }

// Windows' own bar, also with other indicators on it.
bool WindowsBar(PreviewState const& s)
{
    return !Floats(s) && s.barMaterial != L"acrylic" && s.barMaterial != L"clear" && s.barMaterial != L"tinted" && s.barMaterial != L"solid";
}

Recipe BarMaterial(PreviewState const& s, LiteLook const& l)
{
    LiteMaterial m = l.c.panel;
    if (s.barMaterial == L"tinted" && !l.highContrast) {   // as LiteBar mixes it, in apps/litebar/look.h
        const unsigned chosen = s.barTint.starts_with(L'#') ? unsigned(wcstoul(s.barTint.c_str() + 1, nullptr, 16)) & 0xFFFFFF : l.accent;
        const unsigned tint = LiteReadable(chosen, l.light ? 0x000000 : 0xFFFFFF, !l.light);
        const float t = std::clamp(s.barTintStrength, 0, 100) / 100.f;
        m.tint = LiteMix(m.tint, tint, t);
        m.solid = LiteMix(m.solid, tint, t);
        m.tintOpacity += (.8f - m.tintOpacity) * t;
        m.luminosity += (.8f - m.luminosity) * t;
    }
    return Material(s.barMaterial, l, m);
}

double IndicatorWidth(std::wstring const& style, bool active)
{
    return style == L"wide" ? (active ? 24 : 9) : style == L"dot" ? (active ? 32 / 3. : 4) : active ? 16 : 6;
}

struct BarContent { int apps; bool widgets, tray, shortTray; };

struct Taskbar {
    static constexpr double kCell = 44, kWidgets = 124;
    static constexpr int kActive = 3;   // the cell of the app in front

    struct Group { double from, to; };   // where the widgets, the apps or the tray are

    Canvas root, lines, fills, frames, items, apps, tray;   // frames: the outline that is left of a clear bar that floats
    PreviewState now;
    LiteLook look{};
    SolidColorBrush edge;
    double px, width, trayWidth = 0;
    BarContent has;
    std::vector<Plate> plates;
    std::vector<RectangleClip> slots;   // a plate's edge is seen only up to the middle between it and the next
    std::vector<Canvas> cells;
    std::vector<Shapes::Rectangle> dots;
    Rect wall;
    Shapes::Rectangle front{ nullptr };
    TextBlock time{ nullptr }, date{ nullptr };

    // root's corner is the top left of the bar, at (0, s.h - 48) of the stage.
    Taskbar(Stage const& s, PreviewState const& state, double w, BarContent const& content)
        : now(Own(state)), px(s.Px()), width(w), has(content), wall(s.wall)
    {
        look = WindowsBar(now) ? WindowsLook(now.system) : now.system;
        wall.Height += 16;   // the material goes on under the picture's edge, for when the bar rises
        const double top = s.h - 48;
        for (auto const& layer : { lines, fills, frames, items }) root.Children().Append(layer);
        Canvas::SetTop(lines, -top);
        Canvas::SetTop(fills, -top);
        for (auto const& layer : { lines, fills, frames }) layer.IsHitTestVisible(false);
        for (int i = 0; i < 1 + has.widgets + has.tray; ++i) {
            const Plate& p = plates.emplace_back(s, edge);
            Canvas slot;
            slot.Children().Append(p.line);
            slots.push_back(ClipOf(slot, 0));
            lines.Children().Append(slot);
            fills.Children().Append(p.fill);
        }
        const Ink d{ items, look.c, px, s.words };
        if (has.widgets) {
            d.Icon(Weather, 18, 12, 24);
            d.Name(50, 16, L"21 \x00B0" L"C", 12, look.c.text);
            d.Name(50, 32, L"Mostly sunny", 12, look.c.text2);
        }
        d.Put(apps, 0, 0);
        d.Put(tray, 0, 0);
        DrawApps(s.words);
        if (has.tray) DrawTray(s.words);
        if (!state.barOn) items.Opacity(kQuiet);
        Paint(kAtOnce);
        Clock(kAtOnce);
        Arrange(kAtOnce);
    }

    // Switched off it is Windows' own.
    static PreviewState Own(PreviewState s)
    {
        if (s.barOn) return s;
        s.barShape = s.barMaterial = s.barIndicator = L"windows";
        s.clockTimeOnly = s.clockSemibold = false;
        return s;
    }

    void DrawApps(bool words)
    {
        static constexpr App kApps[] = { Logo, Files, Web, Notes, Music, Chat, Design, Budget };
        const bool closeUp = has.apps == 3;   // no Start button, the middle one in front
        for (int i = 0; i < has.apps; ++i) {
            const Ink d{ Canvas(), look.c, px, words };
            const bool active = i == (closeUp ? 1 : std::min(kActive, has.apps - 1));
            if (active) front = d.Box(2, 4, 40, 40, 4, look.highContrast ? look.c.layer : look.c.controlHover, look.c.controlStroke);
            d.Icon(kApps[closeUp ? i + 1 : i], 10, 12, 24);
            if (closeUp || (i && i != has.apps - 1)) {
                const double w = IndicatorWidth(now.barIndicator, active);
                const double h = now.barIndicator == L"dot" ? 4 : 3;
                dots.push_back(d.Box(22 - w / 2, 41 - (h - 3), w, h, h / 2, active ? Opaque(look.accent) : look.c.controlStrong));
                dots.back().Tag(box_value(active));
            }
            Canvas::SetLeft(d.to, kCell * i);
            apps.Children().Append(d.to);
            cells.push_back(d.to);
        }
    }

    void DrawTray(bool words)
    {
        const Ink d{ tray, look.c, px, words };
        trayWidth = has.shortTray ? 108 : 236;
        const double right = has.shortTray ? 90 : 188;
        if (has.shortTray) {
            d.Glyph(14, 24, L'\xE701', 16, look.c.text);
        } else {
            d.Glyph(14, 24, L'\xE70E', 12, look.c.text);
            d.Glyph(44, 24, L'\xE701', 16, look.c.text);
            d.Glyph(68, 24, L'\xE767', 16, look.c.text);
            d.Glyph(94, 24, L'\xEBAA', 16, look.c.text);
            d.Glyph(208, 24, L'\xEA8F', 16, look.c.text);
        }
        wchar_t t[32] = {}, day[32] = {};
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, t, _countof(t));
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, nullptr, nullptr, day, _countof(day), nullptr);
        time = d.Text(right, 16, t, 12, look.c.text, 1);
        date = d.Text(right, 32, day, 12, look.c.text, 1);
    }

    void Paint(Motion const& m)
    {
        const bool clear = now.barMaterial == L"clear" && !look.highContrast;
        if (!clear) {
            const auto bitmap = Wall().Through(BarMaterial(now, look));
            for (auto const& p : plates) SwapIn(p.fill, Wallpapered(bitmap, wall), m);
        }
        Fade(fills, clear ? 0.f : 1.f, m);
        SetEdge(m);
    }

    // Only a floating bar and Windows' own have an edge.
    void SetEdge(Motion const& m)
    {
        const bool floats = Floats(now), clear = now.barMaterial == L"clear" && !look.highContrast;
        edge.Color(ColorOfArgb(floats ? look.c.panelStroke : look.c.flyoutStroke));
        Fade(lines, !clear && (floats || look.highContrast || WindowsBar(now)) ? 1.f : 0.f, m);
        Fade(frames, floats && clear ? 1.f : 0.f, m);
    }

    void Clock(Motion const& m)
    {
        if (!time) return;
        for (auto const& t : { time, date }) t.FontWeight({ uint16_t(now.clockSemibold ? 600 : 400) });
        Fade(date, now.clockTimeOnly ? 0.f : 1.f, m);
        Slide(time, now.clockTimeOnly ? 8.f : 0.f, m);
    }

    // The apps are centered; in a narrow picture between what is left and right of them, with fewer of them.
    void Arrange(Motion const& m)
    {
        const double left = has.widgets ? kWidgets + 40 : has.tray ? 12 : 0, right = width - (has.tray ? trayWidth + 36 : 0);
        const int fit = std::clamp(int((right - left) / kCell), 1, has.apps);
        for (int i = 0; i < has.apps; ++i) cells[i].Visibility(i < fit ? Visibility::Visible : Visibility::Collapsed);
        const double wide = fit * kCell;
        double x = (width - wide) / 2;
        if (x + wide > right) x = std::max(left, (left + right - wide) / 2);
        Canvas::SetLeft(apps, x);
        Canvas::SetLeft(tray, width - trayWidth);

        std::vector<Group> groups;
        if (has.widgets) groups.push_back({ 8, 8 + kWidgets });
        groups.push_back({ x - 2, x + wide + 2 });
        if (has.tray) groups.push_back({ width - trayWidth - 2, width - 8 });

        const bool floats = Floats(now), islands = now.barShape == L"islands";
        const double top = -Canvas::GetTop(fills) + (floats ? 4 : 0), bottom = top + (floats ? 40 : 48 + kRound);
        const double start = floats ? 8 : -kRound, end = width - start;   // Windows' own has its corners outside the picture
        SetEdge(kAtOnce);
        // One bar is these plates end to end, overlapping by their corners, so they can part from there.
        const auto joined = [&](size_t i) { return !islands || groups[i + 1].from - groups[i].to <= 24; };
        const auto middle = [&](size_t i) { return (groups[i].to + groups[i + 1].from) / 2; };
        frames.Children().Clear();
        double from = 0;
        for (size_t i = 0; i < groups.size(); ++i) {
            const bool first = i == 0, last = i + 1 == groups.size();
            const bool openLeft = !first && joined(i - 1), openRight = !last && joined(i);
            const double l = openLeft ? middle(i - 1) - kRound : first && !islands ? start : groups[i].from;
            const double r = openRight ? middle(i) + kRound : last && !islands ? end : groups[i].to;
            plates[i].Place(l, top, r, bottom, px, m);
            Shape(slots[i], first ? -16 : middle(i - 1), 0, last ? width + 16 : middle(i), top + 100, kAtOnce);
            if (!openLeft) from = l;
            if (floats && !openRight) Ink{ frames, look.c, px, false }.Box(from, 4, r - from, 40, kRound, 0, look.c.panelStroke);
        }
        // The highlight and the indicators stay 2 px inside the lower bar.
        for (auto const& d : dots) Slide(d, floats ? -2.f : 0.f, m);
        const auto v = VisualOf(front);
        v.CenterPoint({ 20, 20, 0 });
        const float k = floats ? .9f : 1.f;
        if (m.ms) Animate(v, L"Scale.Y", k, m);
        else v.Scale({ 1, k, 1 });
    }

    void Update(PreviewState const& next, Motion const& fade, Motion const& move)
    {
        const PreviewState was = std::exchange(now, Own(next));
        if (BarMaterial(was, look) != BarMaterial(now, look) || was.barMaterial != now.barMaterial) Paint(fade);
        if (was.clockTimeOnly != now.clockTimeOnly || was.clockSemibold != now.clockSemibold) Clock(fade);
        if (was.barShape != now.barShape) Arrange(move);
        if (was.barIndicator == now.barIndicator) return;
        for (auto const& d : dots) {
            const double from = d.Width(), w = IndicatorWidth(now.barIndicator, unbox_value<bool>(d.Tag()));
            const double h = now.barIndicator == L"dot" ? 4 : 3;
            d.Width(w);
            d.Height(h);
            d.RadiusX(h / 2);
            d.RadiusY(h / 2);
            Canvas::SetLeft(d, 22 - w / 2);
            Canvas::SetTop(d, 44 - h);
            const auto v = VisualOf(d);
            v.CenterPoint({ float(w / 2), 0, 0 });
            if (!move.ms) continue;
            v.Scale({ float(from / w), 1, 1 });
            Animate(v, L"Scale.X", 1.f, move);
        }
    }
};

// ---- a screenshot

constexpr float kCaptureW = 394, kEditW = 676;

bool SnipIsLite(PreviewState const& s) { return s.snipStyle != L"win11"; }

Recipe SnipMaterial(PreviewState const& s, LiteLook const& l, bool lite)
{
    LiteMaterial m = l.c.flyout;
    if (lite && !l.highContrast) {
        if (!l.light) {
            m.tint = l.oled ? 0x000000u : 0x0E0E10u;
            m.tintOpacity = std::min(m.tintOpacity, .30f);
            m.solid = l.oled ? 0x0A0A0Au : 0x141416u;
        } else {
            m.tint = 0xF8F8FAu;
            m.solid = 0xF5F5F7u;
        }
    }
    return Material(s.snipMaterial == L"solid" ? L"solid" : L"acrylic", l, m);
}

// The highlight and the pill/dot of the button that is on, w wide from x on; both bars are 48 high.
void DrawChosen(Ink const& d, LiteLook const& l, double x, double w, bool lite)
{
    d.Box(x + 2, 6, w - 4, 36, lite ? 10 : 4, d.c.hover);
    if (lite) d.Box(x + w / 2 - 2, 36, 4, 4, 2, Opaque(l.accent));
    else d.Box(x + w / 2 - 8, 37, 16, 3, 1.5, Opaque(l.accent));
}

void DrawCaptureBar(Ink const& d, LiteLook const& l, bool lite)
{
    static constexpr struct { wchar_t glyph; wchar_t const* name; double w; } kModes[] = {
        { L'\xF407', L"Region", 92 }, { L'\xF7ED', L"Window", 99 }, { L'\xE9A6', L"Full screen", 114 },
    };
    double x = 4;
    DrawChosen(d, l, x, kModes[0].w, lite);
    for (auto const& m : kModes) {
        const unsigned ink = x == 4 ? OnHover(l) : d.c.text;
        d.Glyph(x + 20, 24, m.glyph, 16, ink);
        d.Name(x + 36, 24, m.name, 14, ink);
        x += m.w;
    }
    d.Glyph(x + 16, 25, L'\xE70D', 8, d.c.text);
    d.Box(x + 36, lite ? 15 : 12, d.px, lite ? 18 : 24, 0, d.c.divider);
    d.Glyph(x + 61, 24, L'\xE711', 12, d.c.text);
}
// The bar of Windows' Snipping Tool.
void DrawWindowsCaptureBar(Ink const& d, LiteLook const& l)
{
    double x = 4;
    for (wchar_t g : { L'\xE722', L'\xE714', L'\xF407', L'\xE823', L'\xE711' }) {
        if (x == 4) d.Box(x, 4, 48, 40, 4, Opaque(l.accent));
        d.Glyph(x + 24, 24, g, 16, x == 4 ? Opaque(l.onAccent) : d.c.text);
        x += 50;
    }
}

// The frame, its handles and the size, all outside the picture that is taken.
void DrawSelection(Ink const& d, LiteLook const& l, double x, double y, double w, double h, bool handles, bool lite)
{
    const unsigned dark = 0x99000000, white = 0xFFFFFFFF;
    const unsigned grip = lite && !l.highContrast ? Opaque(l.accent) : white;
    const double p = d.px;
    if (!d.words) d.Box(x, y, w, h, 0, 0x14FFFFFF);
    d.Box(x - 2 * p, y - 2 * p, w + 4 * p, h + 4 * p, 0, 0, dark);
    d.Box(x - p, y - p, w + 2 * p, h + 2 * p, 0, 0, white);
    if (!handles) return;
    const double arm = 20, t = 3, l0 = x - t, t0 = y - t, r0 = x + w, b0 = y + h;
    for (const bool under : { true, false }) {
        const double g = under ? p : 0;
        const auto bar = [&](double bx, double by, double bw, double bh) {
            d.Box(bx - g, by - g, bw + 2 * g, bh + 2 * g, lite ? 1.5 + g : 0, under ? dark : grip);
        };
        for (double bx : { l0, r0 + t - arm })
            for (double by : { t0, b0 }) bar(bx, by, arm, t);
        for (double bx : { l0, r0 })
            for (double by : { t0, b0 + t - arm }) bar(bx, by, t, arm);
        for (double by : { t0, b0 }) bar(x + w / 2 - 12, by, 24, t);
        for (double bx : { l0, r0 }) bar(bx, y + h / 2 - 12, t, 24);
    }
    const std::wstring size = std::to_wstring(int(w * 2)) + L" \x00D7 " + std::to_wstring(int(h * 2));
    const unsigned badgeBack = Opaque(lite && !l.highContrast ? (l.light ? 0xF5F5F7u : l.oled ? 0x0A0A0Au : 0x141416u) : l.c.flyout.solid);
    d.Box(x - t, y - 36, 88, 24, lite ? 10 : 4, badgeBack, l.c.flyoutStroke);
    d.Name(x - t + 44, y - 24, size, 12, l.c.text, .5);
}

void PutPart(Canvas const& to, Part const& p)
{
    Canvas::SetLeft(p.content, p.at.X);
    Canvas::SetTop(p.content, p.at.Y);
    to.Children().Append(p.content);
}

// The bar for choosing what to capture, its middle at cx: LiteSnip's, or Windows' own while LiteSnip is off.
void PutCaptureBar(Stage const& s, Canvas const& to, PreviewState const& state, LiteLook const& l, bool on, double x0, double y0, double cx, double y)
{
    const bool lite = on && SnipIsLite(state);
    const float w = on ? kCaptureW : 256;
    Part bar;
    bar.at = { float(x0 + cx - w / 2), float(y0 + y), w, 48 };   // on the stage, where the material is
    const Recipe mat = on ? SnipMaterial(state, l, lite) : Material(L"acrylic", l, l.c.flyout);
    const Ink d = Sheet(s, bar, l, mat, l.c.flyoutStroke, on, lite ? 16.f : kRound);
    if (on) DrawCaptureBar(d, l, lite);
    else DrawWindowsCaptureBar(d, l);
    bar.at.X -= float(x0);
    bar.at.Y -= float(y0);
    PutPart(to, bar);
}

Part DrawCapture(Stage const& s, PreviewState const& state, double x, double y)
{
    const LiteLook l = state.snipOn ? state.app : WindowsLook(state.app);
    const bool lite = state.snipOn && SnipIsLite(state);
    Part part;
    part.at = { float(x), float(y), kCaptureW, 320 };
    PutCaptureBar(s, part.content, state, l, state.snipOn, x, y, kCaptureW / 2, 0);
    const Ink d{ part.content, l.c, s.Px(), s.words };
    DrawSelection(d, l, 36, 100, kCaptureW - 72, 216, state.snipOn, lite);
    return part;
}

void DrawEditBar(Ink const& d, LiteLook const& l, bool lite)
{
    double x = 4;
    const auto button = [&](wchar_t g, unsigned ink) {
        d.Glyph(x + 20, 24, g, 16, ink);
        x += 40;
    };
    const auto divide = [&] {
        d.Box(x + 4, lite ? 15 : 12, d.px, lite ? 18 : 24, 0, d.c.divider);
        x += 9;
    };
    button(L'\xF407', d.c.text);
    d.Glyph(x - 2, 25, L'\xE70D', 8, d.c.text2);
    x += 12;
    divide();
    for (wchar_t g : { L'\xE8B0', L'\xE70F', L'\xE739' }) button(g, d.c.text);
    DrawChosen(d, l, x, 40, lite);
    button(L'\xE8AD', OnHover(l));
    for (wchar_t g : { L'\xE8D2', L'\xE727' }) button(g, d.c.text);
    divide();
    d.Box(x + 8, 22, 24, 4, 2, kMarker);
    d.Glyph(x + 46, 25, L'\xE70D', 8, d.c.text2);
    x += 60;
    divide();
    button(L'\xE7A7', d.c.text);
    button(L'\xE7A6', d.c.textDisabled);
    divide();
    button(L'\xE74E', d.c.text);
    d.Glyph(x + 12, 25, L'\xE70D', 8, d.c.text);
    x += 28;
    d.Box(x, 8, 88, 32, lite ? 16 : 4, Opaque(l.accent));
    d.Glyph(x + 20, 24, L'\xE8C8', 16, Opaque(l.onAccent));
    d.Name(x + 34, 24, L"Copy", 14, Opaque(l.onAccent));
    d.Glyph(x + 112, 24, L'\xE711', 12, d.c.text);
}
// A window of no program in particular, in the app's look.
void DrawWindow(Ink const& d, LiteLook const& l, double w, double h)
{
    const LiteColors& c = d.c;
    d.Box(0, 0, w, h, 8, Opaque(c.panel.solid), c.panelStroke);
    d.Box(12, 10, 12, 12, 3, Opaque(l.accent));
    d.Name(32, 16, L"Settings", 12, c.text);
    double x = w - 22;
    for (wchar_t g : { L'\xE8BB', L'\xE922', L'\xE921' }) {
        d.Glyph(x, 16, g, 10, c.text);
        x -= 40;
    }
    const double nav = std::min(116., w * .3);
    double y = 40;
    d.Box(8, y, nav - 8, 28, 4, c.hover);
    d.Box(8, y + 6, 3, 16, 1.5, Opaque(l.accent));
    for (auto s : { L"Home", L"Display", L"Sound", L"Network", L"Privacy" }) {
        if (y + 28 > h - 4) break;
        d.Name(22, y + 14, s, 12, y == 40 ? OnHover(l) : c.text);
        y += 30;
    }
    y = 40;
    bool on = true;
    while (y + 36 <= h - 8) {
        d.Box(nav + 12, y, w - nav - 24, 36, 4, c.card, c.cardStroke);
        d.Name(nav + 26, y + 18, on ? L"Night light" : L"Brightness", 12, c.text);
        const double knob = w - 64;
        d.Box(knob, y + 9, 36, 18, 9, on ? Opaque(l.accent) : 0, on ? 0 : c.controlStrong);
        d.Box(on ? knob + 21 : knob + 4, y + 12, 12, 12, 6, on ? Opaque(l.onAccent) : c.text2);
        on = !on;
        y += 40;
    }
}

// ---- scenes

// A part of the desktop picture that opens its page. It rises a little under the pointer or the keyboard.
Button Area(Part const& part, wchar_t const* name, double px, bool atEdge, Motion const& m, std::function<void()> click)
{
    Button b;
    b.Style(Named(L"PreviewAreaButton"));
    b.Content(part.content);
    b.Width(part.at.Width);
    b.Height(part.at.Height);
    b.CornerRadius({ 8, 8, 8, 8 });
    const auto all = [](double v) { return Thickness{ v, v, v, v }; };
    b.FocusVisualPrimaryThickness(all(2 * px));
    b.FocusVisualSecondaryThickness(all(px));
    b.FocusVisualMargin(all(atEdge ? 2 * px : -4 * px));
    Canvas::SetLeft(b, part.at.X);
    Canvas::SetTop(b, part.at.Y);
    AutomationProperties::SetName(b, name);
    ToolTip tip;
    tip.Content(box_value(name));
    tip.Placement(Primitives::PlacementMode::Top);
    ToolTipService::SetToolTip(b, tip);
    b.Click([click](IInspectable const&, RoutedEventArgs const&) { click(); });
    const auto lift = [m, px](DependencyObject const& o, DependencyProperty const&) {
        const auto b = o.as<Button>();
        Slide(b, b.IsPointerOver() || b.FocusState() == FocusState::Keyboard ? float(-4 * px) : 0.f, m);
    };
    b.RegisterPropertyChangedCallback(Primitives::ButtonBase::IsPointerOverProperty(), lift);
    b.RegisterPropertyChangedCallback(UIElement::FocusStateProperty(), lift);
    return b;
}

void Add(std::wstring& key, LiteLook const& l)
{
    for (unsigned v : { unsigned(l.light), unsigned(l.oled), unsigned(l.highContrast), unsigned(l.transparency), l.accent, l.accentText, l.onAccent })
        key += std::to_wstring(v) + L' ';
    key.append(reinterpret_cast<wchar_t const*>(&l.c), sizeof l.c / sizeof(wchar_t));
}

// What a scene draws again for. The rest of the taskbar's settings change in place.
std::wstring PictureKey(Scene scene, PreviewState const& s)
{
    std::wstring key;
    if (scene != Scene::Screenshot) Add(key, s.system);
    if (scene == Scene::Desktop || scene == Scene::Screenshot) Add(key, s.app);
    if (scene == Scene::Desktop || scene == Scene::Start)
        key += s.startOn ? s.startLayout + L' ' + s.startStyle + L' ' + s.startMaterial + (s.startCompact ? L" c" : L" n") : L"off";
    if (scene == Scene::Desktop || scene == Scene::Taskbar) key += s.barOn ? (s.system.oled && WindowsBar(s) ? L" w" : L" b") : L" off";
    if (scene == Scene::Desktop || scene == Scene::Screenshot) key += s.snipOn ? L" s " + s.snipStyle + L' ' + s.snipMaterial : L" off";
    return key;
}

constexpr double kWide = 1000, kHigh = 220, kBarHigh = 140, kDesktopW = 760, kDesktopH = 427.5, kBarScale = 1.25;

struct Picture {   // what a scene keeps between updates; never its root, which holds this
    Canvas host;
    CompositeTransform fit;
    std::shared_ptr<Taskbar> bar;
    std::wstring key, startLayout;
    double width = 0, barWidth = kDesktopW / kBarScale;
};

// A stage of high x wide picture pixels, with the wallpaper across it. bottom: its lower edge, not its middle.
Stage MakeStage(double wide, double high, double scale, bool words, bool bottom)
{
    const double w = wide / scale, h = high / scale, wallH = std::max(h, w * kWallH / kWallW), wallW = wallH * kWallW / kWallH;
    return { w, h, scale, Rect{ float((w - wallW) / 2), float(bottom ? h - wallH : (h - wallH) / 2), float(wallW), float(wallH) }, words };
}

Canvas MakeLayer(Stage const& s)
{
    Canvas layer;
    ScaleTransform t;
    t.ScaleX(s.scale);
    t.ScaleY(s.scale);
    layer.RenderTransform(t);
    layer.Children().Append(Wallpapered(Wall().sharp, s.wall));
    return layer;
}

void DrawScene(Scene scene, Picture& p, PreviewState const& state, Motion const& rise, Motion const& lift, std::function<void(Scene)> const& clicked,
               Canvas& layer)
{
    if (scene == Scene::Desktop) {
        const Stage s = MakeStage(kDesktopW, kDesktopH, kDesktopW / 1600, false, false);
        layer = MakeLayer(s);
        if (state.startInstalled) {
            const Rect size = StartSize(state);
            const double y = state.startOn && state.startLayout == L"bar" ? (s.h - 48) * .18 : s.h - 60 - size.Height;
            const Part start = DrawStart(s, state, (s.w - size.Width) / 2, y);
            const auto area = Area(start, L"Change Start", s.Px(), false, lift, [clicked] { clicked(Scene::Start); });
            layer.Children().Append(area);
            if (rise.ms && p.startLayout != state.startLayout) {
                Slide(start.content, 32, kAtOnce);
                Slide(start.content, 0, rise);
            }
        }
        p.bar = std::make_shared<Taskbar>(s, state, s.w, BarContent{ 8, true, true, false });
        if (state.barInstalled) {
            layer.Children().Append(Area({ p.bar->root, { 0, float(s.h - 48), float(s.w), 48 } }, L"Change the taskbar", s.Px(), true, lift,
                                         [clicked] { clicked(Scene::Taskbar); }));
        } else {
            Canvas::SetTop(p.bar->root, s.h - 48);
            layer.Children().Append(p.bar->root);
        }
        if (state.snipInstalled) {
            const double cx = state.startInstalled ? 1576 - kCaptureW : (s.w - kCaptureW) / 2;
            const double cy = state.startInstalled ? 72 : 160;
            layer.Children().Append(Area(DrawCapture(s, state, cx, cy), L"Change screenshots", s.Px(), false, lift,
                                         [clicked] { clicked(Scene::Screenshot); }));
        }
        return;
    }
    if (scene == Scene::Start) {
        const bool bar = state.startOn && state.startLayout == L"bar";
        const Rect sz = StartSize(state);
        const Stage s = MakeStage(kWide, kHigh, bar ? .85 : .75, true, false);
        layer = MakeLayer(s);
        const Part start = DrawStart(s, state, (s.w - sz.Width) / 2, bar ? (s.h - sz.Height) / 2 : 28);
        PutPart(layer, start);
        if (rise.ms && p.startLayout != state.startLayout) {
            Slide(start.content, 16, kAtOnce);
            Slide(start.content, 0, rise);
        }
        return;
    }
    if (scene == Scene::Taskbar) {
        const Stage s = MakeStage(kWide, kBarHigh, kBarScale, true, true);
        layer = MakeLayer(s);
        p.bar = std::make_shared<Taskbar>(s, state, p.barWidth, BarContent{ 8, false, true, false });
        Canvas::SetTop(p.bar->root, s.h - 48);
        layer.Children().Append(p.bar->root);
        return;
    }
    const Stage s = MakeStage(kWide, kHigh, .8, true, false);
    layer = MakeLayer(s);
    const LiteLook l = state.snipOn ? state.app : WindowsLook(state.app);
    const double w = 480, h = 146, x = (s.w - w) / 2, y = state.snipOn ? 56 : 88;
    const Ink all{ layer, l.c, s.Px(), true };
    GeometryGroup around;   // everything but the selection
    for (Rect const& r : { Rect{ 0, 0, float(s.w), float(s.h) }, Rect{ float(x), float(y), float(w), float(h) } }) {
        RectangleGeometry g;
        g.Rect(r);
        around.Children().Append(g);
    }
    Shapes::Path dim;
    dim.Data(around);
    dim.Fill(Solid(0x73000000));
    all.Put(dim, 0, 0);
    const Ink window{ Canvas(), l.c, s.Px(), true };
    DrawWindow(window, l, w - 48, h - 20);
    all.Put(window.to, x + 24, y + 10);
    if (!state.snipOn) {
        DrawSelection(all, l, x, y, w, h, false, false);
        PutCaptureBar(s, layer, state, l, false, 0, 0, s.w / 2, 20);
        return;
    }
    const bool lite = SnipIsLite(state);
    // The arrow points at the first switch.
    for (auto const& [x2, y2] : { std::pair{ 84., 52. }, std::pair{ 20., 1. }, std::pair{ 9.5, 17.6 } }) {
        Shapes::Line line;
        line.X1(0);
        line.Y1(0);
        line.X2(-x2);
        line.Y2(y2);
        line.Stroke(Solid(kMarker));
        line.StrokeThickness(4);
        line.StrokeStartLineCap(PenLineCap::Round);
        line.StrokeEndLineCap(PenLineCap::Round);
        all.Put(line, x + w - 98, y + 72);
    }
    DrawSelection(all, l, x, y, w, h, true, lite);
    Part bar;
    bar.at = { float((s.w - kEditW) / 2), float(y + h + 11), kEditW, 48 };
    DrawEditBar(Sheet(s, bar, l, SnipMaterial(state, l, lite), l.c.flyoutStroke, true, lite ? 16.f : kRound), l, lite);
    PutPart(layer, bar);
}

void SetFrame(Border const& root, LiteLook const& l)
{
    root.BorderThickness({ 1, 1, 1, 1 });
    root.CornerRadius({ 8, 8, 8, 8 });
    root.BorderBrush(Solid(l.c.cardStroke));
    root.HighContrastAdjustment(ElementHighContrastAdjustment::None);
}

}

Preview MakePreview(Scene scene, PreviewState const& state, std::function<void(Scene)> clicked)
{
    const bool desktop = scene == Scene::Desktop, taskbar = scene == Scene::Taskbar;
    const double wide = desktop ? kDesktopW : kWide, high = desktop ? kDesktopH : taskbar ? kBarHigh : kHigh;
    const double need = desktop ? kDesktopW : scene == Scene::Start ? 640 : 580;   // narrower than this, the picture shrinks
    Border root;
    root.MaxWidth(wide + 2);
    root.Height(high + 2);
    const auto p = std::make_shared<Picture>();
    root.Child(p->host);
    p->host.RenderTransform(p->fit);

    const auto update = [root, p, scene, clicked](PreviewState const& s) {
        Wall().Refresh();
        const bool moves = s.system.animations && !p->key.empty();
        const std::wstring key = PictureKey(scene, s);
        if (key != p->key) {
            Canvas layer{ nullptr };
            DrawScene(scene, *p, s, moves ? kEnter : kAtOnce, s.system.animations ? kMove : kAtOnce, clicked, layer);
            SwapIn(p->host, layer, moves ? kMove : kAtOnce);
            SetFrame(root, s.app);
            p->key = key;
            p->startLayout = s.startLayout;
        } else if (p->bar) {
            p->bar->Update(s, moves ? kMove : kAtOnce, moves ? kEnter : kAtOnce);
        }
    };
    update(state);

    root.SizeChanged([p, taskbar, wide, high, need](IInspectable const& sender, SizeChangedEventArgs const& e) {
        const double w = std::max(1., e.NewSize().Width - 2.);
        if (w == p->width) return;
        const double k = std::min(1., w / need);
        p->width = w;
        p->fit.ScaleX(k);
        p->fit.ScaleY(k);
        if (taskbar) {   // both of its ends show at any width
            p->barWidth = p->bar->width = w / k / kBarScale;
            p->bar->Arrange(kAtOnce);
        } else {
            p->fit.TranslateX((w - wide * k) / 2);
        }
        sender.as<FrameworkElement>().Height(high * k + 2);
    });
    return { root, update };
}

FrameworkElement MakeTilePicture(std::wstring const& setting, std::wstring const& value, PreviewState const& state)
{
    Wall().Refresh();
    PreviewState s = state;
    s.startOn = s.barOn = true;
    if (s.barMaterial == L"clear") s.barMaterial = L"acrylic";   // a shape needs something to show it
    const double w = 200, h = 120;
    Canvas layer{ nullptr };
    if (setting == L"litestart.layout" && (value == L"classic" || value == L"bar")) {
        s.startLayout = value;
        const Rect sz = StartSize(s);
        const Stage stage = MakeStage(w, h, .25, false, false);
        layer = MakeLayer(stage);
        const Part start = DrawStart(stage, s, (stage.w - sz.Width) / 2, value == L"bar" ? (stage.h - sz.Height) / 2 : 56);
        PutPart(layer, start);
    } else if (setting == L"litebar.shape" && (value == L"windows" || value == L"floating" || value == L"islands")) {
        s.barShape = value;
        const Stage stage = MakeStage(w, h, .62, false, true);
        layer = MakeLayer(stage);
        const Taskbar bar(stage, s, stage.w, { 3, false, true, true });
        Canvas::SetTop(bar.root, stage.h - 48);
        layer.Children().Append(bar.root);
    } else if (setting == L"litebar.indicator" && (value == L"windows" || value == L"wide" || value == L"dot")) {
        s.barIndicator = value;
        s.barShape = L"windows";
        const Stage stage = MakeStage(w, h, 1.4, false, true);
        layer = MakeLayer(stage);
        const Taskbar bar(stage, s, stage.w, { 3, false, false, false });
        Canvas::SetTop(bar.root, stage.h - 48);
        layer.Children().Append(bar.root);
    } else if (setting == L"theme" && (value == L"windows" || value == L"oled")) {
        const Stage stage = MakeStage(w, h, .5, false, false);
        layer = MakeLayer(stage);
        const auto window = [&](bool light, bool oled, double from, double to) {
            LiteLook l = state.app;
            if (!l.highContrast) {
                l.light = light;
                l.oled = oled;
                l.c = oled ? kLiteOled : light ? kLiteLight : kLiteDark;
                l.accent = LiteReadable(l.accent, l.c.panel.solid, light);
                l.onAccent = LiteContrast(l.accent, 0x000000) > LiteContrast(l.accent, 0xFFFFFF) ? 0x000000 : 0xFFFFFF;
            }
            const Ink d{ Canvas(), l.c, stage.Px(), false };
            DrawWindow(d, l, 328, 220);
            Shape(ClipOf(d.to, 0), from, -8, to, 260, kAtOnce);
            Canvas::SetLeft(d.to, 36);
            Canvas::SetTop(d.to, 32);
            layer.Children().Append(d.to);
        };
        if (value == L"oled") {
            window(false, true, -8, 400);
        } else {
            window(true, false, -8, 164);
            window(false, false, 164, 400);
        }
    } else {
        return Grid();
    }
    Border root;
    root.Width(w);
    root.Height(h);
    Canvas host;
    host.Children().Append(layer);
    root.Child(host);
    SetFrame(root, state.app);
    root.CornerRadius({ 4, 4, 4, 4 });
    return root;
}

void RefreshWallpaper()
{
    Wall().Refresh(true);
}
