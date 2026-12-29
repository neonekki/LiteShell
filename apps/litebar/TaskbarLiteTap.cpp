// TaskbarLiteTap.dll: the part of LiteBar that lives in explorer.exe.
//
// Windows 11 draws the taskbar in XAML. TaskbarLite.exe loads this DLL into explorer with a message hook. The DLL then
// attaches to XAML diagnostics (what Visual Studio's live visual tree uses), which tells it when a taskbar, a button or a
// hover preview appears. Nothing else wakes it: no timer runs and nothing polls while the taskbar rests.
//
//   Taskbar.TaskbarFrame > Grid#RootGrid
//       > Taskbar.TaskbarBackground#BackgroundControl > Grid > [our plates], Rectangle#BackgroundFill, #BackgroundStroke
//       > ItemsRepeater#TaskbarFrameRepeater > Taskbar.TaskListButton...
//   SystemTray.SystemTrayFrame > #SystemTrayFrameGrid, beside the frame or inside the repeater
//
// Rules that keep explorer alive:
//   - Every write to an element of Windows goes through Set(), which remembers what was there, so everything can go back.
//   - Nothing is written inside a callback, an event or a layout pass. Those only post a message to our window.
//   - Everything XAML belongs to the taskbar's thread and lives in one heap object, released by the unload and never at
//     process exit.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef GetCurrentTime
#include <commctrl.h>
#include <ocidl.h>
#include <xamlom.h>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Text.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include "look.h"
#include "tap.h"

using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Media;
using Value = winrt::Windows::Foundation::IInspectable;
using winrt::Windows::Foundation::Point;
using winrt::Windows::Foundation::Rect;
using winrt::Windows::UI::Text::FontWeight;

// Windows' XAML diagnostics has this interface too, but xamlom.h does not declare it. Without UnregisterInstance the
// diagnostics keep every element they reported alive.
struct __declspec(uuid("735941a2-3ee3-495a-8da9-972627003075")) IXamlDiagnosticsTestHooks : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE UnregisterInstance(InstanceHandle handle) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryGetDispatcherQueueForObject(InstanceHandle handle, ::IInspectable** queue) = 0;
};

// A property of Windows' that we changed (weak ref so closed buttons/flyouts are never pinned in RAM).
struct Written {
    winrt::weak_ref<DependencyObject> object;
    DependencyProperty property;
    Value before, ours;              // before: DependencyProperty.UnsetValue when it had no value of its own
    unsigned pass;
};

struct Bar {
    winrt::weak_ref<FrameworkElement> frame;
    FrameworkElement::Loaded_revoker loaded;
    FrameworkElement::Unloaded_revoker unloaded;
    FrameworkElement::SizeChanged_revoker sized;
    FrameworkElement::LayoutUpdated_revoker layout;
    // Found again on every pass:
    Panel host{ nullptr };           // the Grid with BackgroundFill, where our plates go
    FrameworkElement row{ nullptr }; // the buttons
    FrameworkElement tray{ nullptr };
    UIElement trayHolder{ nullptr }; // the row's child that holds the tray, on builds that put it there
    double height = 48, inset = 4;   // inset: above and below a floating plate; 0 on a vertical bar, which keeps its shape

    std::vector<Border> plates;
    std::vector<Span> spans;         // where the islands are; empty with one plate
    ULONGLONG second = 0, quietUntil = 0;
    int changes = 0, overruns = 0;   // see PlacePlates
};

struct Look {
    winrt::com_ptr<IXamlDiagnostics> diag;
    winrt::com_ptr<IXamlDiagnosticsTestHooks> hooks;
    std::vector<std::unique_ptr<Bar>> bars;
    std::vector<winrt::weak_ref<FrameworkElement>> trays, flyouts;
    std::map<std::pair<void*, void*>, Written> written;
    unsigned pass = 0;
    bool partial = false, clock = false;
};

static HINSTANCE g_dll;
static HWND g_window;                // on the taskbar's thread, which owns *g
static DWORD g_thread;
static Look* g;
static BarSettings g_set;
static LiteLook g_look;
static int g_mode;
static bool g_applyPosted, g_platesPosted, g_stopped;
static bool g_off;                   // Windows' look until the next TAP_APPLY
static HANDLE g_attaching, g_sited;  // the attach thread, and the event SetSite sets
static volatile LONG g_inside, g_unloading;   // g_inside: threads inside OnVisualTreeChange

enum { MSG_CHANGED = WM_APP + 10, MSG_PLATES, MSG_PROBE, MSG_STOP, MSG_LEAVE };   // WM_APP + 1 and 2 are the exe's
enum { TIMER_RELEASE = 1, TIMER_RELOAD, TIMER_RETRY, TIMER_PROBE, TIMER_PROBE_END, TIMER_APPLY, TIMER_PLATES };

#define LOG(...) LogLine(LOG_FILE, __VA_ARGS__)

static void PostOnce(bool& posted, UINT msg)
{
    if (!posted && !g_stopped) posted = PostMessageW(g_window, msg, 0, 0) != FALSE;
}

// ---- writing with a way back

template <typename T> static bool SameAs(const Value& a, const Value& b)
{
    const auto x = a.try_as<T>(), y = b.try_as<T>();
    return x && y && *x == *y;
}

static bool Same(const Value& a, const Value& b)
{
    if (a == b) return true;
    if (!a || !b) return false;
    return SameAs<double>(a, b) || SameAs<Thickness>(a, b) || SameAs<Point>(a, b) || SameAs<Visibility>(a, b) || SameAs<FontWeight>(a, b);
}

static const Written* FindWritten(const DependencyObject& o, const DependencyProperty& p)
{
    const auto it = g->written.find({ winrt::get_abi(o), winrt::get_abi(p) });
    return it == g->written.end() ? nullptr : &it->second;
}

// What the property has without us.
static Value Original(const DependencyObject& o, const DependencyProperty& p)
{
    const Value now = o.ReadLocalValue(p);
    const Written* w = FindWritten(o, p);
    return w && Same(now, w->ours) ? w->before : now;
}

static void Set(const DependencyObject& o, const DependencyProperty& p, const Value& value)
{
    const Value now = o.ReadLocalValue(p), before = Original(o, p);
    g->written.insert_or_assign({ winrt::get_abi(o), winrt::get_abi(p) }, Written{ o, p, before, value, g->pass });
    if (!Same(now, value)) o.SetValue(p, value);
}

// Puts back everything this pass did not ask for.
static void RestoreOthers()
{
    for (auto it = g->written.begin(); it != g->written.end();) {
        if (it->second.pass == g->pass) { ++it; continue; }
        const Written w = it->second;
        it = g->written.erase(it);
        const DependencyObject obj = w.object.get();
        if (!obj) continue;
        try {
            if (!Same(obj.ReadLocalValue(w.property), w.ours)) continue;   // Windows wrote its own value since
            if (w.before == DependencyProperty::UnsetValue()) obj.ClearValue(w.property);
            else obj.SetValue(w.property, w.before);
        } catch (const winrt::hresult_error& e) {
            LOG(L"could not restore a property: 0x%08X", (unsigned)e.code());
        }
    }
}

// Scales and then moves the drawing, not the layout. Windows animates sizes and brushes on these elements, never this.
static void Reshape(const FrameworkElement& e, double scaleX, double scaleY, float originY, double moveY)
{
    if (scaleX == 1 && scaleY == 1 && !moveY) return;
    const Written* w = FindWritten(e, UIElement::RenderTransformProperty());
    CompositeTransform t = w ? w->ours.try_as<CompositeTransform>() : nullptr;
    if (!t || t.ScaleX() != scaleX || t.ScaleY() != scaleY || t.TranslateY() != moveY) {
        t = CompositeTransform();
        t.ScaleX(scaleX), t.ScaleY(scaleY), t.TranslateY(moveY);
    }
    Set(e, UIElement::RenderTransformOriginProperty(), winrt::box_value(Point{ .5f, originY }));
    Set(e, UIElement::RenderTransformProperty(), t);
}

// ---- the plates we draw behind the buttons

static winrt::Windows::UI::Color ToColor(unsigned argb)
{
    return { (BYTE)(argb >> 24), (BYTE)(argb >> 16), (BYTE)(argb >> 8), (BYTE)argb };
}

// Changes the brush that is there when the kind stays. Never shared: one brush on two monitors breaks acrylic.
static void Paint(const Border& plate, const PlateFill& f, bool stroke)
{
    const Brush have = plate.Background();
    if (f.kind == PlateFill::ACRYLIC) {
        AcrylicBrush b = have.try_as<AcrylicBrush>();
        if (!b) b = AcrylicBrush(), b.BackgroundSource(AcrylicBackgroundSource::Backdrop);
        b.TintColor(ToColor(0xFF000000 | f.m.tint));
        b.TintOpacity(f.m.tintOpacity);
        b.TintLuminosityOpacity((double)f.m.luminosity);
        b.FallbackColor(ToColor(0xFF000000 | f.m.solid));
        if (b != have) plate.Background(b);
    } else {
        SolidColorBrush b = have.try_as<SolidColorBrush>();
        if (!b) b = SolidColorBrush();
        b.Color(ToColor(f.kind == PlateFill::SOLID ? 0xFF000000 | f.m.solid : 0));
        if (b != have) plate.Background(b);
    }
    SolidColorBrush line = plate.BorderBrush().try_as<SolidColorBrush>();
    if (!line) plate.BorderBrush(line = SolidColorBrush());
    line.Color(ToColor(g_look.c.panelStroke));
    const double t = stroke ? 1 : 0;
    plate.BorderThickness({ t, t, t, t });
}

static void SetPlateCount(Bar& b, size_t n)
{
    while (b.plates.size() > n) {
        const Border p = b.plates.back();
        b.plates.pop_back();
        uint32_t at = 0;
        if (const auto from = VisualTreeHelper::GetParent(p).try_as<Panel>(); from && from.Children().IndexOf(p, at)) from.Children().RemoveAt(at);
    }
    while (b.plates.size() < n) {
        Border p;
        p.IsHitTestVisible(false);
        b.host.Children().InsertAt(0, p);
        b.plates.push_back(p);
    }
}

static std::vector<Span> MeasureIslands(const Bar& b)
{
    std::vector<Span> items;
    const auto add = [&](const FrameworkElement& e) {
        if (!e || e.Visibility() != Visibility::Visible) return;
        const Rect r = e.TransformToVisual(b.host).TransformBounds({ 0, 0, (float)e.ActualWidth(), (float)e.ActualHeight() });
        items.push_back({ r.X, r.X + r.Width });
    };
    for (int i = 0, n = VisualTreeHelper::GetChildrenCount(b.row); i < n; i++) {
        const auto child = VisualTreeHelper::GetChild(b.row, i).try_as<FrameworkElement>();
        if (child != b.trayHolder) add(child);
    }
    add(b.tray);
    return Islands(items, (float)b.host.ActualWidth());
}

static bool Floats(const Bar& b) { return g_set.shape != SHAPE_WINDOWS && b.inset; }

// Whether the bar gets a plate of ours instead of Windows' fill. A contrast theme keeps Windows' own unless the shape is ours.
static bool OwnBar(const Bar& b) { return Floats(b) || (g_set.material != MATERIAL_WINDOWS && !g_look.highContrast); }

static bool WantsIslands(const Bar& b) { return g_set.shape == SHAPE_ISLANDS && b.host && b.row && b.tray && b.inset && b.overruns < 3; }

static void SetState(int state)
{
    const HWND tray = FindWindowW(TRAY_CLASS, nullptr);
    if (state) SetPropW(tray, LITEBAR_STATE_PROPERTY, (HANDLE)(INT_PTR)state);
    else RemovePropW(tray, LITEBAR_STATE_PROPERTY);
}

static void PlacePlates(Bar& b)
{
    if (!b.host) return SetPlateCount(b, 0);
    std::vector<Span> spans;
    const ULONGLONG now = GetTickCount64();
    if (WantsIslands(b) && now >= b.quietUntil) {
        spans = MeasureIslands(b);
        if (now - b.second > 1000) b.second = now, b.changes = 0;
        if (!SameSpans(spans, b.spans) && ++b.changes > 20) {   // something keeps moving: one plate, and another try soon
            LOG(L"the islands changed more than 20 times in a second");
            b.quietUntil = now + 2000;
            b.overruns++;
            spans.clear();
            SetTimer(g_window, TIMER_RETRY, 2100, nullptr);
            SetState(LITEBAR_STATE_PARTIAL);
        }
    }
    const bool floats = Floats(b);
    const PlateFill fill = PlateFillFor(g_set, g_look);
    SetPlateCount(b, !spans.empty() ? spans.size() : floats || (OwnBar(b) && fill.kind != PlateFill::NONE) ? 1 : 0);
    for (size_t i = 0; i < b.plates.size(); i++) {
        const Border& p = b.plates[i];
        Paint(p, fill, floats);
        const double r = floats ? 8 : 0;
        p.CornerRadius({ r, r, r, r });
        if (!spans.empty()) {
            p.HorizontalAlignment(HorizontalAlignment::Left);
            p.Margin({ spans[i].left, b.inset, 0, b.inset });
            p.Width(spans[i].right - spans[i].left);
        } else {
            p.HorizontalAlignment(HorizontalAlignment::Stretch);
            p.Margin(floats ? Thickness{ kPlateSide, b.inset, kPlateSide, b.inset } : Thickness{});
            p.ClearValue(FrameworkElement::WidthProperty());
        }
    }
    b.spans = std::move(spans);
}

// ---- finding and styling the elements

static FrameworkElement Find(const DependencyObject& from, std::wstring_view name)
{
    for (int i = 0, n = VisualTreeHelper::GetChildrenCount(from); i < n; i++) {
        const DependencyObject child = VisualTreeHelper::GetChild(from, i);
        const auto e = child.try_as<FrameworkElement>();
        if (e && e.Name() == name) return e;
        if (const auto deeper = Find(child, name)) return deeper;
    }
    return nullptr;
}

static DependencyObject Top(DependencyObject o)
{
    while (const auto up = VisualTreeHelper::GetParent(o)) o = up;
    return o;
}

// The child of `of` that e is in, or null.
static UIElement ChildAbove(const DependencyObject& e, const DependencyObject& of)
{
    for (DependencyObject o = e, up{ nullptr }; o; o = up)
        if ((up = VisualTreeHelper::GetParent(o)) == of) return o.try_as<UIElement>();
    return nullptr;
}

enum Where { OUTSIDE, IN_ROW, IN_TRAY, SKIP };

// b is null for a tray that is in no taskbar frame's tree. Returns where the element's children are.
static Where StyleElement(const FrameworkElement& e, std::wstring_view name, Bar* b, Where where)
{
    if (name == L"SystemTrayFrameGrid") {
        if (b) b->tray = e;
        if (b && where == IN_ROW) b->trayHolder = ChildAbove(e, b->row);
        return IN_TRAY;
    }
    if (where == OUTSIDE) {
        if (b && name == L"TaskbarFrameRepeater") {
            b->row = e;
            return IN_ROW;
        }
        if (b && !b->host && name == L"BackgroundControl") {
            const auto fill = Find(e, L"BackgroundFill"), line = Find(e, L"BackgroundStroke");
            if (fill) b->host = VisualTreeHelper::GetParent(fill).try_as<Panel>();
            if (b->host && OwnBar(*b)) {
                Set(fill, UIElement::OpacityProperty(), winrt::box_value(0.));
                if (line) Set(line, UIElement::OpacityProperty(), winrt::box_value(0.));
            }
            return SKIP;
        }
        return OUTSIDE;
    }

    const bool floats = b && Floats(*b);
    if (name == L"BackgroundElement" || name == L"MultiWindowElement" || name == L"SharedWindowElement" || name == L"BackgroundBorder") {
        // Hover plates end 2 inside our plate. Only the drawing shrinks: the whole height stays clickable.
        const double full = floats ? b->height - 2 * b->inset : 0;
        if (floats) Reshape(e, 1, (full - 4) / full, .5f, 0);
    } else if (name == L"RunningIndicator") {
        // Windows sets the width (6, active 16) and the color per state, so a scale keeps every state working. The radii
        // undo the stretch of the round ends.
        const double lift = floats ? -2 : 0;
        if (g_set.indicator == INDICATOR_WIDE) {
            Reshape(e, 1.5, 1, 1, lift);
            Set(e, Shapes::Rectangle::RadiusXProperty(), winrt::box_value(1.));
        } else if (g_set.indicator == INDICATOR_DOT) {
            Reshape(e, 2 / 3., 4 / 3., 1, lift);
            Set(e, Shapes::Rectangle::RadiusXProperty(), winrt::box_value(3.));
        } else {
            Reshape(e, 1, 1, 1, lift);
        }
    } else if (name == L"ProgressIndicator") {
        if (floats) Reshape(e, 1, 1, 1, -2);
    } else if (name == L"TimeInnerTextBlock" || name == L"DateInnerTextBlock") {
        g->clock = true;
        if (g_set.semibold) Set(e, TextBlock::FontWeightProperty(), winrt::box_value(FontWeight{ 600 }));
        if (g_set.timeOnly && name == L"DateInnerTextBlock") Set(e, UIElement::VisibilityProperty(), winrt::box_value(Visibility::Collapsed));
    }
    return where;
}

static void Walk(const DependencyObject& o, Bar* b, Where where)
{
    if (const auto e = o.try_as<FrameworkElement>()) {
        const winrt::hstring name = e.Name();
        if (!name.empty()) where = StyleElement(e, name, b, where);
        if (where == SKIP) return;
    }
    for (int i = 0, n = VisualTreeHelper::GetChildrenCount(o); i < n; i++) Walk(VisualTreeHelper::GetChild(o, i), b, where);
}

static void OnLayout(const Bar& b)
{
    if (g_platesPosted || g_stopped || !WantsIslands(b) || GetTickCount64() < b.quietUntil) return;
    g_platesPosted = true;
    SetTimer(g_window, TIMER_PLATES, 16, nullptr);   // coalesce layout bursts to ~60 Hz
}

static bool StyleBar(Bar& b, std::vector<DependencyObject>& roots)
{
    const FrameworkElement frame = b.frame.get();
    const auto changed = [](auto&&...) { PostOnce(g_applyPosted, MSG_CHANGED); };
    const Panel host = b.host;
    b.host = nullptr, b.row = b.tray = nullptr, b.trayHolder = nullptr;
    if (!frame.IsLoaded()) {   // Windows still builds it, or took it away: writing now can crash explorer
        SetPlateCount(b, 0);
        b.layout.revoke();
        // Only now: a Loaded handler on a loaded element makes XAML call it not loaded.
        if (!b.loaded) b.loaded = frame.Loaded(winrt::auto_revoke, changed);
        return false;
    }
    if (!b.sized) {
        b.unloaded = frame.Unloaded(winrt::auto_revoke, changed);
        b.sized = frame.SizeChanged(winrt::auto_revoke, changed);
    }
    b.height = frame.ActualHeight();
    b.inset = b.height > frame.ActualWidth() ? 0 : b.height < 40 ? 2 : kPlateTop;
    roots.push_back(Top(frame));
    Walk(roots.back(), &b, OUTSIDE);
    if (b.host != host) SetPlateCount(b, 0);

    if (Floats(b) && b.row) {
        // The first button's hover plate then starts 4 inside our plate. The tray already ends 4 inside it, and keeps its
        // Show desktop strip in the screen's corner.
        auto m = winrt::unbox_value_or<Thickness>(Original(b.row, FrameworkElement::MarginProperty()), {});
        m.Left += 10;
        if (!b.trayHolder) m.Right += 10;   // keeps centered buttons centered
        Set(b.row, FrameworkElement::MarginProperty(), winrt::box_value(m));
    }
    PlacePlates(b);
    if (!WantsIslands(b)) b.layout.revoke();
    else if (!b.layout) b.layout = frame.LayoutUpdated(winrt::auto_revoke, [p = &b](auto&&...) {
        try { OnLayout(*p); } catch (...) {}
    });

    if (g_set.shape != SHAPE_WINDOWS && (!b.inset || !b.row || (g_set.shape == SHAPE_ISLANDS && !WantsIslands(b)))) g->partial = true;
    if (!b.host && OwnBar(b)) g->partial = true;
    return true;
}

static void StylePreview(const FrameworkElement& flyout)
{
    if (g_set.preview == PREVIEW_WINDOWS || g_look.highContrast) return;
    const auto surface = Find(flyout, L"HoverFlyoutBackground").try_as<Border>();
    const auto fill = surface ? Find(surface, L"BackgroundFill") : nullptr;
    if (!fill) return;
    if (g_set.preview == PREVIEW_COLOR) {
        const auto color = ToColor((unsigned)(g_set.previewOpacity * 255 / 100) << 24 | g_set.previewColor);
        const Written* w = FindWritten(surface, Border::BackgroundProperty());
        SolidColorBrush b = w ? w->ours.try_as<SolidColorBrush>() : nullptr;
        if (!b || b.Color() != color) b = SolidColorBrush(color);
        Set(surface, Border::BackgroundProperty(), b);
    }
    Set(fill, UIElement::OpacityProperty(), winrt::box_value(0.));
}

// Explorer never clears the taskbar window's surface. A mode change or a fullscreen game can leave white in it, which shows
// through a clear bar. GDI's black has no alpha, so it composes as nothing.
static void ClearSurface(HWND w)
{
    RECT r;
    const HDC dc = GetWindowRect(w, &r) ? GetDCEx(w, nullptr, DCX_WINDOW | DCX_CACHE) : nullptr;
    if (!dc) return;
    OffsetRect(&r, -r.left, -r.top);
    FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
    ReleaseDC(w, dc);
}

static LRESULT CALLBACK SurfaceProc(HWND w, UINT m, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR)
{
    if (m == WM_PAINT) ClearSurface(w);
    if (m == WM_NCDESTROY) RemoveWindowSubclass(w, SurfaceProc, id);
    return DefSubclassProc(w, m, wp, lp);
}

static std::vector<HWND> Taskbars()
{
    std::vector<HWND> out;
    EnumThreadWindows(g_thread, [](HWND w, LPARAM lp) -> BOOL {
        wchar_t cls[64];
        if (GetClassNameW(w, cls, 64) && (!lstrcmpW(cls, TRAY_CLASS) || !lstrcmpW(cls, SECONDARY_TRAY_CLASS))) ((std::vector<HWND>*)lp)->push_back(w);
        return TRUE;
    }, (LPARAM)&out);
    return out;
}

static void SignalReady()
{
    if (const HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, TAP_READY_EVENT)) SetEvent(e), CloseHandle(e);
}

// Styles what is there now and puts back the rest. Runs from the message loop only.
static void Apply()
{
    g_applyPosted = false;
    g->pass++;
    g->partial = g->clock = false;
    std::vector<DependencyObject> roots;
    size_t styled = 0;
    for (auto it = g->bars.begin(); it != g->bars.end();) {
        if (!(*it)->frame.get()) { it = g->bars.erase(it); continue; }
        try {
            styled += StyleBar(**it, roots);
        } catch (const winrt::hresult_error& e) {
            LOG(L"a taskbar could not be styled: 0x%08X %s", (unsigned)e.code(), e.message().c_str());
            g->partial = true;
        }
        ++it;
    }
    const auto each = [](std::vector<winrt::weak_ref<FrameworkElement>>& list, auto&& style) {
        for (auto it = list.begin(); it != list.end();) {
            const FrameworkElement e = it->get();
            if (!e) { it = list.erase(it); continue; }
            try {
                style(e);
            } catch (const winrt::hresult_error&) {}   // it closed meanwhile
            ++it;
        }
    };
    each(g->trays, [&](const FrameworkElement& tray) {
        const DependencyObject root = Top(tray);
        if (std::find(roots.begin(), roots.end(), root) == roots.end()) Walk(root, nullptr, OUTSIDE);
    });
    each(g->flyouts, StylePreview);
    RestoreOthers();

    if ((g_set.timeOnly || g_set.semibold) && !g->clock) g->partial = true;
    const std::vector<HWND> taskbars = Taskbars();
    const bool needsClear = g_set.material == MATERIAL_CLEAR || g_set.shape != SHAPE_WINDOWS;
    for (HWND w : taskbars) {
        DWORD_PTR data;
        if (!needsClear) RemoveWindowSubclass(w, SurfaceProc, 1);
        else if (!GetWindowSubclass(w, SurfaceProc, 1, &data) && SetWindowSubclass(w, SurfaceProc, 1, 0)) ClearSurface(w);
    }
    if (styled && !g_off) SetState(g->partial ? LITEBAR_STATE_PARTIAL : LITEBAR_STATE_APPLIED);
    if (styled && styled >= taskbars.size()) SignalReady();
}

static void Reload()
{
    g_set = g_off ? BarSettings{} : BarSettingsLoad();
    LiteLookLoad(LITE_MODE_SYSTEM, &g_look);
    for (auto& b : g->bars) b->overruns = 0, b->quietUntil = 0;
    Apply();
}

// ---- probe: what a first run on a new Windows build should look at. Changes nothing.

#define PROBE(...) LogLine(PROBE_FILE, __VA_ARGS__)
static int g_layouts;

static std::wstring Describe(const Brush& b)
{
    wchar_t s[160] = L"none";
    const auto hex = [](winrt::Windows::UI::Color c) { return (unsigned)c.A << 24 | (unsigned)c.R << 16 | (unsigned)c.G << 8 | c.B; };
    if (const auto a = b.try_as<AcrylicBrush>()) {
        const auto lum = a.TintLuminosityOpacity();
        swprintf_s(s, L"acrylic source %d tint %08X opacity %.2f luminosity %.2f fallback %08X", (int)a.BackgroundSource(), hex(a.TintColor()),
                   a.TintOpacity(), lum ? lum.Value() : -1., hex(a.FallbackColor()));
    } else if (const auto c = b.try_as<SolidColorBrush>()) {
        swprintf_s(s, L"solid %08X", hex(c.Color()));
    } else if (b) {
        return winrt::get_class_name(b).c_str();
    }
    return s;
}

static void ProbeTree(const DependencyObject& o, const UIElement& root, int depth)
{
    if (const auto e = o.try_as<FrameworkElement>()) {
        const Rect r = e.TransformToVisual(root).TransformBounds({ 0, 0, (float)e.ActualWidth(), (float)e.ActualHeight() });
        const Thickness m = e.Margin();
        const auto shape = e.try_as<Shapes::Shape>();
        PROBE(L"%*s%s#%s %gx%g at %g,%g margin %g,%g,%g,%g opacity %g%s%s%s", depth * 2, L"", winrt::get_class_name(o).c_str(), e.Name().c_str(),
              r.Width, r.Height, r.X, r.Y, m.Left, m.Top, m.Right, m.Bottom, e.Opacity(), e.Visibility() == Visibility::Visible ? L"" : L" collapsed",
              shape ? L" fill " : L"", shape ? Describe(shape.Fill()).c_str() : L"");
    } else {
        PROBE(L"%*s%s", depth * 2, L"", winrt::get_class_name(o).c_str());
    }
    for (int i = 0, n = VisualTreeHelper::GetChildrenCount(o); i < n; i++) ProbeTree(VisualTreeHelper::GetChild(o, i), root, depth + 1);
}

static void Probe()
{
    LiteLook app;
    LiteLookLoad(LITE_MODE_APP, &app);
    PROBE(L"%zu taskbar windows, %zu frames, %zu trays. Windows mode: system %s, apps %s. Transparency %s. UnregisterInstance %s", Taskbars().size(),
          g->bars.size(), g->trays.size(), g_look.light ? L"light" : L"dark", app.light ? L"light" : L"dark", g_look.transparency ? L"on" : L"off",
          g->hooks ? L"found" : L"MISSING");
    int number = 0;
    for (auto& p : g->bars) try {
        Bar& b = *p;
        const FrameworkElement frame = b.frame.get();
        if (!frame) continue;
        const DependencyObject root = Top(frame);
        PROBE(L"\r\n==== taskbar %d: %gx%g, theme %s, scale %.2f", ++number, frame.ActualWidth(), frame.ActualHeight(),
              frame.ActualTheme() == ElementTheme::Light ? L"light" : L"dark", frame.XamlRoot() ? frame.XamlRoot().RasterizationScale() : 0.);
        if (const auto fill = Find(root, L"BackgroundFill")) b.host = VisualTreeHelper::GetParent(fill).try_as<Panel>();
        b.row = Find(root, L"TaskbarFrameRepeater");
        b.tray = Find(root, L"SystemTrayFrameGrid");
        if (b.tray && b.row) b.trayHolder = ChildAbove(b.tray, b.row);
        PROBE(L"plate host %s, buttons %s, tray %s", b.host ? L"found" : L"MISSING", b.row ? L"found" : L"MISSING",
              !b.tray ? L"NOT IN THIS TREE" : b.trayHolder ? L"inside the buttons' row" : L"beside the buttons' row");
        if (b.host && b.row && b.tray)
            for (const Span& s : MeasureIslands(b)) PROBE(L"island %g to %g", s.left, s.right);
        ProbeTree(root, root.as<UIElement>(), 0);
        if (!b.layout) b.layout = frame.LayoutUpdated(winrt::auto_revoke, [](auto&&...) { g_layouts++; });
    } catch (const winrt::hresult_error& e) {
        PROBE(L"stopped: 0x%08X %s", (unsigned)e.code(), e.message().c_str());
    }
    for (auto& tray : g->trays)
        if (const auto t = tray.get()) PROBE(L"tray %gx%g under %s", t.ActualWidth(), t.ActualHeight(), winrt::get_class_name(Top(t)).c_str());
}

// ---- the diagnostics' side: may run on any of explorer's XAML threads

// The hidden windows, one per XAML thread that reported something. Each gives its thread's elements back 200 ms after the
// last report: an element has to be released on its own thread, and not while Windows still builds the tree.
static thread_local HWND t_window;
static SRWLOCK g_windowsLock = SRWLOCK_INIT;
static std::vector<HWND>* g_windows;

static HWND MakeWindow(HWND parent)
{
    const HWND w = CreateWindowExW(0, TAP_WINDOW_CLASS, nullptr, WS_POPUP, 0, 0, 0, 0, parent, nullptr, g_dll, nullptr);
    if (!w) return nullptr;
    SetWindowLongPtrW(w, GWLP_USERDATA, (LONG_PTR) new std::vector<InstanceHandle>);
    AcquireSRWLockExclusive(&g_windowsLock);
    g_windows->push_back(w);
    ReleaseSRWLockExclusive(&g_windowsLock);
    return t_window = w;
}

static void ReleaseLater(InstanceHandle h)
{
    if (!h || !g->hooks || (!t_window && !MakeWindow(HWND_MESSAGE))) return;
    ((std::vector<InstanceHandle>*)GetWindowLongPtrW(t_window, GWLP_USERDATA))->push_back(h);
    SetTimer(t_window, TIMER_RELEASE, 200, nullptr);
}

static void ReleaseNow(HWND w)
{
    KillTimer(w, TIMER_RELEASE);
    std::vector<InstanceHandle> list;
    list.swap(*(std::vector<InstanceHandle>*)GetWindowLongPtrW(w, GWLP_USERDATA));
    std::sort(list.begin(), list.end());
    list.erase(std::unique(list.begin(), list.end()), list.end());
    for (const InstanceHandle h : list) g->hooks->UnregisterInstance(h);
}

static bool IsType(const VisualElement& v, const wchar_t* type)
{
#ifdef LITEBAR_TEST   // the test host cannot teach XAML explorer's types: its elements carry the last part as their name
    return v.Name && !wcscmp(v.Name, wcsrchr(type, L'.') + 1);
#else
    return v.Type && !wcscmp(v.Type, type);
#endif
}

static void OnAdded(const VisualElement& v)
{
    static const wchar_t* const names[] = { L"BackgroundControl", L"BackgroundFill", L"BackgroundStroke", L"TaskbarFrameRepeater",
        L"SystemTrayFrameGrid", L"BackgroundElement", L"MultiWindowElement", L"SharedWindowElement", L"BackgroundBorder", L"RunningIndicator",
        L"ProgressIndicator", L"TimeInnerTextBlock", L"DateInnerTextBlock", L"HoverFlyoutBackground" };
    const bool frame = IsType(v, L"Taskbar.TaskbarFrame"), tray = IsType(v, L"SystemTray.SystemTrayFrame");
    if (frame || tray || IsType(v, L"Taskbar.FlyoutFrame")) {
        Value o;
        winrt::check_hresult(g->diag->GetIInspectableFromHandle(v.Handle, (::IInspectable**)winrt::put_abi(o)));
        const auto e = o.as<FrameworkElement>();
        if (!frame) {
            auto& list = tray ? g->trays : g->flyouts;
            if (std::none_of(list.begin(), list.end(), [&](const auto& have) { return have.get() == e; })) list.push_back(e);
        } else if (std::none_of(g->bars.begin(), g->bars.end(), [&](const auto& b) { return b->frame.get() == e; })) {
            g->bars.push_back(std::make_unique<Bar>());
            g->bars.back()->frame = e;
        }
    } else if (!v.Name || std::none_of(std::begin(names), std::end(names), [&](const wchar_t* n) { return !wcscmp(n, v.Name); })) {
        return;
    }
    PostOnce(g_applyPosted, MSG_CHANGED);
}

// {A7D3F1C2-6B4E-4E8A-9C21-5D8E7B2F4A63}
static const CLSID kTapClass = { 0xa7d3f1c2, 0x6b4e, 0x4e8a, { 0x9c, 0x21, 0x5d, 0x8e, 0x7b, 0x2f, 0x4a, 0x63 } };

// Both objects are static, so nobody's late Release can reach freed memory.
static struct Tap final : IObjectWithSite, IVisualTreeServiceCallback2 {
    STDMETHODIMP QueryInterface(REFIID riid, void** out) override
    {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IObjectWithSite)) *out = static_cast<IObjectWithSite*>(this);
        else if (riid == __uuidof(IVisualTreeServiceCallback) || riid == __uuidof(IVisualTreeServiceCallback2)) *out = static_cast<IVisualTreeServiceCallback2*>(this);
        else return *out = nullptr, E_NOINTERFACE;
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }

    STDMETHODIMP SetSite(IUnknown* site) override
    {
        if (!site || !g || g->diag) return S_OK;
        const HRESULT hr = site->QueryInterface(__uuidof(IXamlDiagnostics), g->diag.put_void());
        if (SUCCEEDED(hr)) site->QueryInterface(__uuidof(IXamlDiagnosticsTestHooks), g->hooks.put_void());
        FreeLibrary(g_dll);   // InitializeXamlDiagnosticsEx loaded us once more and never lets go
        SetEvent(g_sited);
        return hr;
    }
    STDMETHODIMP GetSite(REFIID, void** out) override { return *out = nullptr, E_NOTIMPL; }

    STDMETHODIMP OnVisualTreeChange(ParentChildRelation relation, VisualElement v, VisualMutationType type) override
    {
        InterlockedIncrement(&g_inside);
        try {
            if (type == Add && GetCurrentThreadId() == g_thread) OnAdded(v);
        } catch (...) {}
        ReleaseLater(v.Handle);
        ReleaseLater(relation.Parent);
        // Ours to free: Windows gives them away with the struct.
        SysFreeString(v.Name), SysFreeString(v.Type), SysFreeString(v.SrcInfo.FileName), SysFreeString(v.SrcInfo.Hash);
        InterlockedDecrement(&g_inside);
        return S_OK;
    }
    STDMETHODIMP OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) override { return S_OK; }
} g_tap;

static struct Factory final : IClassFactory {
    STDMETHODIMP QueryInterface(REFIID riid, void** out) override
    {
        const bool ok = riid == __uuidof(IUnknown) || riid == __uuidof(IClassFactory);
        *out = ok ? this : nullptr;
        return ok ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** out) override
    {
        *out = nullptr;
        return outer ? CLASS_E_NOAGGREGATION : g_tap.QueryInterface(riid, out);
    }
    STDMETHODIMP LockServer(BOOL) override { return S_OK; }
} g_factory;

// ---- attaching

// Watching elements also turns on Windows' composition diagnostics, which corrupt memory when two threads draw at once.
// Windows skips them when HKLM\Software\Microsoft\XAML\Debug DisableCompositionDiag is 1. It reads that once, on the thread
// that subscribes, so our thread answers for the registry instead of changing the PC.
static DWORD g_answering;   // the thread that gets our answer

static LSTATUS WINAPI AnswerOpenKey(HKEY key, LPCWSTR name, DWORD options, REGSAM access, PHKEY out)
{
    const LSTATUS r = RegOpenKeyExW(key, name, options, access, out);
    if (r == ERROR_SUCCESS || GetCurrentThreadId() != g_answering || !name || _wcsicmp(name, L"Software\\Microsoft\\XAML\\Debug")) return r;
    return RegOpenKeyExW(key, L"Software\\Microsoft", options, access, out);   // the value is only read from a key that opens
}

static LSTATUS WINAPI AnswerQueryValue(HKEY key, LPCWSTR name, LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD size)
{
    if (GetCurrentThreadId() != g_answering || !name || _wcsicmp(name, L"DisableCompositionDiag"))
        return RegQueryValueExW(key, name, reserved, type, data, size);
    if (type) *type = REG_DWORD;
    const bool fits = !data || (size && *size >= sizeof(DWORD));
    if (data && fits) *(DWORD*)data = 1;
    if (size) *size = sizeof(DWORD);
    return fits ? ERROR_SUCCESS : ERROR_MORE_DATA;
}

static void** ImportSlot(HMODULE module, const char* name)
{
    BYTE* base = (BYTE*)module;
    const auto nt = (const IMAGE_NT_HEADERS*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.Size) return nullptr;
    for (auto d = (const IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; d++) {
        auto names = (const IMAGE_THUNK_DATA*)(base + d->OriginalFirstThunk);
        auto slots = (IMAGE_THUNK_DATA*)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++)
            if (!IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) && !strcmp(((const IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData))->Name, name))
                return (void**)&slots->u1.Function;
    }
    return nullptr;
}

static void* Swap(void** slot, void* with)
{
    DWORD protect;
    if (!slot || !with || !VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &protect)) return nullptr;
    void* const had = InterlockedExchangePointer(slot, with);
    VirtualProtect(slot, sizeof(void*), protect, &protect);
    return had;
}

static HRESULT Attach()
{
    wchar_t self[MAX_PATH];
    const DWORD n = GetModuleFileNameW(g_dll, self, MAX_PATH);
    if (!n || n >= MAX_PATH) return E_FAIL;
    const HMODULE xaml = LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto initialize = xaml ? (decltype(&InitializeXamlDiagnosticsEx))GetProcAddress(xaml, "InitializeXamlDiagnosticsEx") : nullptr;
    if (!initialize) return E_NOINTERFACE;

    HRESULT hr = E_FAIL;
    for (int i = 1; i <= 500; i++) {   // not found: this is not the name Windows listens to
        wchar_t name[40];
        swprintf_s(name, L"VisualDiagConnection%d", i);
        hr = initialize(name, GetCurrentProcessId(), L"", self, kTapClass, nullptr);
        if (hr != HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) break;
    }
    if (FAILED(hr)) return hr;
    if (WaitForSingleObject(g_sited, 5000) != WAIT_OBJECT_0 || !g->diag) return HRESULT_FROM_WIN32(ERROR_TIMEOUT);

    const auto service = g->diag.try_as<IVisualTreeService3>();
    if (!service || !g->hooks) {
        if (!g->hooks) LOG(L"IXamlDiagnosticsTestHooks unavailable: refusing to attach to prevent Explorer XAML memory leaks");
        return E_NOINTERFACE;
    }
    void **open = ImportSlot(xaml, "RegOpenKeyExW"), **query = ImportSlot(xaml, "RegQueryValueExW");
    g_answering = GetCurrentThreadId();
    void *const realOpen = Swap(open, (void*)AnswerOpenKey), *const realQuery = Swap(query, (void*)AnswerQueryValue);
    if (!realOpen || !realQuery) LOG(L"composition diagnostics stay on: Windows.UI.Xaml.dll reads the registry another way");
    // On this thread of its own: Windows waits for every XAML thread in here, which can hang when one of them calls it.
    hr = service->AdviseVisualTreeChange(&g_tap);
    Swap(query, realQuery);
    Swap(open, realOpen);
    g_answering = 0;
    return hr;
}

static DWORD WINAPI AttachThread(void*)
{
    const HRESULT hr = Attach();
    if (FAILED(hr)) LOG(L"could not attach to the taskbar's XAML: 0x%08X. Another taskbar tool may hold it", (unsigned)hr);
    if (FAILED(hr)) PostMessageW(g_window, TAP_UNLOAD, 0, 0);
    else if (g_mode == TAP_MODE_PROBE) PostMessageW(g_window, MSG_PROBE, 0, 0);
    return 0;
}

// ---- leaving

static void TurnOff()
{
    g_off = true;
    Reload();
    SetState(LITEBAR_STATE_NONE);
}

// Runs once nothing can hold the DLL in explorer. The look is off already.
static void Stop()
{
    if (g_mode == TAP_MODE_LOOK) TurnOff();   // again: a taskbar may have come since
    g_stopped = true;
    g->bars.clear();
    if (g->diag)
        if (const auto service = g->diag.try_as<IVisualTreeService3>()) service->UnadviseVisualTreeChange(&g_tap);
}

static DWORD WINAPI UnloadThread(void*)
{
    // Windows' part of the attaching never ends when a XAML thread died without cleaning up. The DLL then stays, with
    // Windows' look on, and the next TAP_APPLY uses it again.
    if (WaitForSingleObject(g_attaching, 10000) != WAIT_OBJECT_0) {
        LOG(L"Windows still attaches the DLL: it stays loaded until explorer restarts");
        g_unloading = 0;
        return 0;
    }
    const HANDLE stopped = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stopped || !PostMessageW(g_window, MSG_STOP, (WPARAM)stopped, 0) || WaitForSingleObject(stopped, 30000) != WAIT_OBJECT_0) {
        LOG(L"the taskbar did not answer: the DLL stays loaded until explorer restarts");
        return 0;
    }
    CloseHandle(stopped);
    for (int i = 0; g_inside && i < 500; i++) Sleep(10);

    // A window that answers proves that its thread is out of our code. The taskbar's is last: it lets go of the diagnostics.
    AcquireSRWLockExclusive(&g_windowsLock);
    const std::vector<HWND> windows(g_windows->rbegin(), g_windows->rend());
    ReleaseSRWLockExclusive(&g_windowsLock);
    bool out = !g_inside;
    for (const HWND w : windows) {
        DWORD_PTR r = 0;
        if (IsWindow(w) && !SendMessageTimeoutW(w, MSG_LEAVE, 0, 0, SMTO_NORMAL, 10000, &r) && IsWindow(w)) out = false;
    }
    if (!out) {   // never pull the code from under a running thread: stay loaded, doing nothing
        LOG(L"a thread did not answer: the DLL stays loaded until explorer restarts");
        return 0;
    }
    UnregisterClassW(TAP_WINDOW_CLASS, g_dll);
    delete g_windows;
    CloseHandle(g_attaching);
    CloseHandle(g_sited);
    FreeLibraryAndExitThread(g_dll, 0);
}

static LRESULT Handle(HWND w, UINT m, WPARAM wp)
{
    const bool live = !g_stopped && g_mode == TAP_MODE_LOOK;
    switch (m) {
    case WM_TIMER:
        if (wp == TIMER_RELEASE) return ReleaseNow(w), 0;
        KillTimer(w, wp);
        if (wp == TIMER_RELOAD && live) Reload();
        if (wp == TIMER_RETRY && live) Apply();
        if (wp == TIMER_APPLY && live) Apply();
        if (wp == TIMER_PLATES) {
            g_platesPosted = false;
            if (live) for (auto& b : g->bars) PlacePlates(*b);
        }
        if (wp == TIMER_PROBE) Probe(), SetTimer(w, TIMER_PROBE_END, 10000, nullptr);
        if (wp == TIMER_PROBE_END) {
            PROBE(L"\r\nLayoutUpdated in 10 seconds: %d on %zu taskbars", g_layouts, g->bars.size());
            PostMessageW(w, TAP_UNLOAD, 0, 0);
        }
        return 0;
    case TAP_APPLY:
        g_off = false;
        if (live) Reload(), SignalReady();
        return 0;
    case TAP_UNLOAD:
        if (w != g_window) return 0;
        if (live) TurnOff();   // at once, whatever keeps the DLL here
        if (!InterlockedExchange(&g_unloading, 1))
            if (const HANDLE t = CreateThread(nullptr, 0, UnloadThread, nullptr, 0, nullptr)) CloseHandle(t);
        return 0;
    case MSG_CHANGED:
        if (live) SetTimer(w, TIMER_APPLY, 16, nullptr);   // coalesce rapid visual tree bursts
        return 0;
    case MSG_PLATES:
        g_platesPosted = false;
        if (live) for (auto& b : g->bars) PlacePlates(*b);
        return 0;
    case MSG_PROBE:
        SetTimer(w, TIMER_PROBE, 1500, nullptr);   // the elements arrive in a burst
        return 0;
    case MSG_STOP:
        Stop();
        return 0;
    case MSG_LEAVE:
        if (g->hooks) ReleaseNow(w);
        if (w == g_window) {
            delete g;
            g = nullptr;
            winrt::clear_factory_cache();
        }
        DestroyWindow(w);
        return 0;
    }
    return 0;
}

static LRESULT CALLBACK WndProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_TIMER || m >= WM_APP) {
        try {
            Handle(w, m, wp);
        } catch (const winrt::hresult_error& e) {
            LOG(L"message %u failed: 0x%08X %s", m, (unsigned)e.code(), e.message().c_str());
        } catch (...) {}
        if (m == MSG_STOP) SetEvent((HANDLE)wp);
        return 0;
    }
    if (m == WM_NCDESTROY) {
        delete (std::vector<InstanceHandle>*)SetWindowLongPtrW(w, GWLP_USERDATA, 0);
        t_window = nullptr;
    }
    if (w == g_window && LiteLookChanged(m, wp, lp)) SetTimer(w, TIMER_RELOAD, 100, nullptr);   // Windows sends several
    return DefWindowProcW(w, m, wp, lp);
}

// Runs on the taskbar's thread, inside the exe's ping.
static void Start(int mode)
{
    if (g_window) return;
    WNDCLASSW c = {};
    c.lpfnWndProc = WndProc;
    c.hInstance = g_dll;
    c.lpszClassName = TAP_WINDOW_CLASS;
    HMODULE pinned;   // the hook's own reference goes away with the hook
    if (!RegisterClassW(&c) || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)&g_factory, &pinned)) return;
    g_thread = GetCurrentThreadId();
    g_mode = mode;
    g = new Look;
    g_windows = new std::vector<HWND>;
    g_set = BarSettingsLoad();
    LiteLookLoad(LITE_MODE_SYSTEM, &g_look);
    g_sited = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_window = MakeWindow(nullptr);   // a real top-level window: it hears about theme changes
    g_attaching = g_window ? CreateThread(nullptr, 0, AttachThread, nullptr, 0, nullptr) : nullptr;
    if (!g_attaching) LOG(L"could not start in explorer (error %lu)", GetLastError());
}

extern "C" __declspec(dllexport) LRESULT CALLBACK TapHookProc(int code, WPARAM wp, LPARAM lp)
{
    const auto msg = (const CWPSTRUCT*)lp;
    if (code >= 0 && msg->message == WM_NULL && msg->wParam == TAP_PING) Start((int)msg->lParam);
    return CallNextHookEx(nullptr, code, wp, lp);
}

#pragma comment(linker, "/EXPORT:DllGetClassObject,PRIVATE")
extern "C" HRESULT __stdcall DllGetClassObject(REFCLSID clsid, REFIID riid, void** out)
{
    return clsid == kTapClass ? g_factory.QueryInterface(riid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

BOOL WINAPI DllMain(HINSTANCE dll, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) g_dll = dll;
    return TRUE;
}
