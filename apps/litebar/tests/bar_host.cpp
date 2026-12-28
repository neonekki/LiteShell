// A stand-in for explorer: three taskbars with the class names, element names and structure of Windows' own (from build
// 26300's resources), which the test build of LiteBar styles. Nothing here touches the real taskbar.
//
//   tests\test.cmd                    builds and runs everything
//   bar_host.exe --test [rounds]      the checks below, with windows far off the screen
//   bar_host.exe --show [light]       three bars over a picture, for looking at; ends when its window is closed
//   bar_host.exe --sit                the bars only, off the screen
//
// The settings come from %APPDATA%\LiteBar; --test points APPDATA at a folder of its own.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef GetCurrentTime
#include <objidl.h>
#include <inspectable.h>
#include <gdiplus.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Text.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Markup.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>
#include "ini_values.h"
#include "../tap.h"
#pragma comment(lib, "gdiplus.lib")

using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Hosting;
using namespace winrt::Windows::UI::Xaml::Media;

// ---- the taskbars

// A Grid that says it is one of explorer's own controls.
enum Kind { FRAME, BACKGROUND, BUTTON, EXTENSION, TRAY, FLYOUT };
static const wchar_t* const kNames[] = { L"Taskbar.TaskbarFrame", L"Taskbar.TaskbarBackground", L"Taskbar.TaskListButton",
                                         L"Taskbar.TaskbarExtensionElement", L"SystemTray.SystemTrayFrame", L"Taskbar.FlyoutFrame" };
template <int K> struct Named : GridT<Named<K>> {
    winrt::hstring GetRuntimeClassName() const { return kNames[K]; }
};
template <int K> static Grid Make(const wchar_t* name)
{
    Grid g = winrt::make<Named<K>>();
    g.Name(name);
    return g;
}

static UIElement Parse(std::wstring xaml)
{
    xaml.insert(xaml.find_first_of(L" >"), L" xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' xmlns:x='http://schemas.microsoft.com/winfx/2006/xaml'");
    return Markup::XamlReader::Load(xaml).as<UIElement>();
}

static bool g_light;

static Grid Background(const wchar_t* name)
{
    Grid control = Make<BACKGROUND>(name);
    control.IsHitTestVisible(false);
    control.Children().Append(Parse(std::wstring(L"<Grid><Rectangle Name='BackgroundFill'><Rectangle.Fill><AcrylicBrush BackgroundSource='Backdrop' ") +
        (g_light ? L"TintColor='#F3F3F3' TintOpacity='0' TintLuminosityOpacity='0.9' FallbackColor='#EEEEEE'" : L"TintColor='#202020' TintOpacity='0.5' TintLuminosityOpacity='0.96' FallbackColor='#1C1C1C'") +
        L"/></Rectangle.Fill></Rectangle><Rectangle Name='BackgroundStroke' Height='1' VerticalAlignment='Top' Fill='" + (g_light ? L"#0F000000" : L"#33757575") + L"'/></Grid>"));
    return control;
}

// state: 0 a pinned app, 1 open, 2 active, 3 several windows
static UIElement AppButton(const wchar_t* color, const wchar_t* glyph, int state)
{
    Grid b = Make<BUTTON>(L"TaskListButton");
    b.Width(44);
    const std::wstring text = g_light ? L"#" : L"#";
    std::wstring x = L"<Grid Name='IconPanel' Margin='2,4,2,4'>";
    if (state == 3) x += L"<Border Name='MultiWindowElement' Width='8' HorizontalAlignment='Right' CornerRadius='8' BorderThickness='1' Background='" + text + (g_light ? L"30FFFFFF" : L"12FFFFFF") + L"'/>";
    x += L"<Border Name='BackgroundElement' CornerRadius='4' BorderThickness='1' Margin='0,0," + std::to_wstring(state == 3 ? 5 : 0) + L",0' BorderBrush='" +
         (state >= 2 ? g_light ? L"#0F000000" : L"#12FFFFFF" : L"#00FFFFFF") + L"' Background='" + (state >= 2 ? g_light ? L"#B3FFFFFF" : L"#15FFFFFF" : L"#00FFFFFF") + L"'/>";
    if (state) x += std::wstring(L"<Rectangle Name='RunningIndicator' Height='3' Width='") + (state == 2 ? L"16" : L"6") + L"' Margin='0,0,0,1' VerticalAlignment='Bottom' RadiusX='1.5' RadiusY='1.5' Fill='" +
         (state == 2 ? g_light ? L"#005FB8" : L"#60CDFF" : g_light ? L"#72000000" : L"#8BFFFFFF") + L"'/>";
    x += std::wstring(L"<Border Width='24' Height='24' CornerRadius='5' Background='") + color + L"'><FontIcon FontFamily='Segoe Fluent Icons' FontSize='14' Foreground='White' Glyph='" + glyph + L"'/></Border></Grid>";
    b.Children().Append(Parse(x));
    return b;
}

static Grid Tray()
{
    const std::wstring ink = g_light ? L"#E4000000" : L"#FFFFFF";
    const auto omni = [&](const wchar_t* name, const std::wstring& inside, const wchar_t* back) {
        return std::wstring(L"<Grid Name='") + name + L"' Grid.Column='" + (wcscmp(name, L"ControlCenterButton") ? wcscmp(name, L"NotifyIconStack") ? L"2" : L"0" : L"1") +
               L"'><Border Name='BackgroundBorder' Margin='0,4,0,4' CornerRadius='4' Background='" + back + L"'/>" + inside + L"</Grid>";
    };
    const auto glyph = [&](const wchar_t* g) { return L"<FontIcon Margin='4,0,4,0' FontFamily='Segoe Fluent Icons' FontSize='16' Foreground='" + ink + L"' Glyph='" + g + L"'/>"; };
    Grid frame = Make<TRAY>(L"SystemTrayFrame");
    frame.HorizontalAlignment(HorizontalAlignment::Right);
    frame.Children().Append(Parse(L"<Grid Name='SystemTrayFrameGrid'><Grid.ColumnDefinitions><ColumnDefinition Width='Auto'/><ColumnDefinition Width='Auto'/><ColumnDefinition Width='Auto'/><ColumnDefinition Width='12'/></Grid.ColumnDefinitions>" +
        omni(L"NotifyIconStack", L"<Grid Width='32'>" + glyph(L"&#xE70E;") + L"</Grid>", L"#00FFFFFF") +
        omni(L"ControlCenterButton", L"<StackPanel Orientation='Horizontal' Margin='4,0,4,0'>" + glyph(L"&#xE701;") + glyph(L"&#xE767;") + glyph(L"&#xE83F;") + L"</StackPanel>", g_light ? L"#B3FFFFFF" : L"#0FFFFFFF") +
        omni(L"NotificationCenterButton", L"<Grid Name='ContainerGrid' Padding='8,0,8,0'><StackPanel Margin='0,-2,-1,0' VerticalAlignment='Center'>"
             L"<TextBlock Name='TimeInnerTextBlock' Text='21:48' FontSize='12' TextAlignment='Right' Foreground='" + ink + L"'/>"
             L"<TextBlock Name='DateInnerTextBlock' Text='28/12/2026' FontSize='12' TextAlignment='Right' Foreground='" + ink + L"'/></StackPanel></Grid>", L"#00FFFFFF") + L"</Grid>"));
    return frame;
}

// Window.Current has it, no header does: without it XAML paints an opaque page behind our bars, which explorer's have not.
struct __declspec(uuid("06636c29-5a17-458d-8ea2-2422d997a922")) IWindowPrivate : ::IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_TransparentBackground(boolean* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_TransparentBackground(boolean value) = 0;
};

struct TestBar {
    HWND window = nullptr;
    DesktopWindowXamlSource source{ nullptr };
    Grid root{ nullptr }, frame{ nullptr }, row{ nullptr };
    bool centered = true, trayInRow = false;
};
static TestBar g_bars[3];
static winrt::weak_ref<FrameworkElement> g_released;   // a removed button, which has to die

// Windows' row places its buttons itself; columns do here.
static void Arrange(TestBar& b)
{
    const auto star = [] { ColumnDefinition c; c.Width({ 1, GridUnitType::Star }); return c; };
    const auto fit = [] { ColumnDefinition c; c.Width(GridLengthHelper::Auto()); return c; };
    auto columns = b.row.ColumnDefinitions();
    columns.Clear();
    if (b.centered) columns.Append(star());
    for (const UIElement& e : b.row.Children()) {
        const bool extension = winrt::get_class_name(e) == kNames[EXTENSION];
        if (extension) columns.Append(star());
        Grid::SetColumn(e.as<FrameworkElement>(), (int)columns.Size());
        columns.Append(fit());
    }
    if (!b.trayInRow) columns.Append(star());
}

static Grid MakeFrame(TestBar& b)
{
    Grid frame = Make<FRAME>(L"TaskbarFrame"), inner;
    inner.Name(L"RootGrid");
    b.row = Grid();
    b.row.Name(L"TaskbarFrameRepeater");
    const wchar_t* const colors[] = { L"#0078D4", L"#E8A33D", L"#7B61FF", L"#10893E", L"#C239B3", L"#D13438", L"#00B7C3", L"#4A5459" };
    const wchar_t* const glyphs[] = { L"&#xE8FC;", L"&#xE8B7;", L"&#xE943;", L"&#xE8BD;", L"&#xE8D6;", L"&#xE714;", L"&#xE774;", L"&#xE756;" };
    const int states[] = { 0, 1, 2, 0, 3, 1, 0, 1 };
    for (int i = 0, n = &b == g_bars ? 8 : &b == g_bars + 1 ? 5 : 3; i < n; i++) b.row.Children().Append(AppButton(colors[i], glyphs[i], states[i]));
    inner.Children().Append(Background(L"BackgroundControl"));
    inner.Children().Append(b.row);
    frame.Children().Append(inner);
    if (b.trayInRow) {
        Grid holder = Make<EXTENSION>(L"");
        holder.Children().Append(Tray());
        b.row.Children().Append(holder);
    }
    Arrange(b);
    return b.frame = frame;
}

static void MakeBar(TestBar& b, const wchar_t* cls, int x, int y, int w, int h)
{
    b.window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, cls, L"", 0x96000000 & ~WS_VISIBLE, x, y, w, h, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    // What explorer sets on its own taskbar: the window composes with what is behind it.
    struct { int state, flags; unsigned color; int animation; } accent = { 2, 0x13, 0, 0 };
    struct { int attribute; void* data; SIZE_T size; } data = { 19, &accent, sizeof accent };
    const auto set = (BOOL(WINAPI*)(HWND, void*))GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute");
    set(b.window, &data);
    winrt::check_hresult(Window::Current().as<IWindowPrivate>()->put_TransparentBackground(TRUE));
    b.source = DesktopWindowXamlSource();
    const auto native = b.source.as<IDesktopWindowXamlSourceNative>();
    winrt::check_hresult(native->AttachToWindow(b.window));
    HWND island;
    winrt::check_hresult(native->get_WindowHandle(&island));
    b.root = Grid();
    b.root.RequestedTheme(g_light ? ElementTheme::Light : ElementTheme::Dark);
    b.root.Children().Append(MakeFrame(b));
    if (!b.trayInRow) b.root.Children().Append(Tray());
    b.source.Content(b.root);
    SetWindowPos(island, nullptr, 0, 0, w, h, SWP_SHOWWINDOW | SWP_NOZORDER);
    ShowWindow(b.window, SW_SHOWNOACTIVATE);
}

static LRESULT CALLBACK BarProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_SIZE)
        if (const HWND island = GetWindow(w, GW_CHILD)) SetWindowPos(island, nullptr, 0, 0, LOWORD(lp), HIWORD(lp), SWP_NOZORDER | SWP_NOMOVE);
    if (m == WM_CLOSE) return PostQuitMessage(0), 0;
    return DefWindowProcW(w, m, wp, lp);
}

static void MakeBars(int x, int y, int w, int step)
{
    g_bars[1].centered = false, g_bars[1].trayInRow = true;
    for (int i = 0; i < 3; i++) MakeBar(g_bars[i], i ? SECONDARY_TRAY_CLASS : TRAY_CLASS, x, y + i * step, w, 48 * GetDpiForSystem() / 96);
}

// A hover preview: a window of its own, like Windows' popup.
static TestBar g_preview;
static void MakePreview(int x, int y)
{
    TestBar& p = g_preview;
    p.window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"LiteBarTest.Preview", L"", WS_POPUP, x, y, 240, 180, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    p.source = DesktopWindowXamlSource();
    const auto native = p.source.as<IDesktopWindowXamlSourceNative>();
    winrt::check_hresult(native->AttachToWindow(p.window));
    HWND island;
    native->get_WindowHandle(&island);
    Grid flyout = Make<FLYOUT>(L"FlyoutFrame"), inner;
    inner.Name(L"HoverFlyoutGrid");
    Border surface;
    surface.Name(L"HoverFlyoutBackground");
    surface.CornerRadius({ 8, 8, 8, 8 });
    surface.Child(Background(L"HoverFlyoutBackgroundControl"));
    inner.Children().Append(surface);
    flyout.Children().Append(inner);
    p.source.Content(flyout);
    SetWindowPos(island, nullptr, 0, 0, 240, 180, SWP_SHOWWINDOW | SWP_NOZORDER);
    ShowWindow(p.window, SW_SHOWNOACTIVATE);
}

// ---- the checks. They run on a second thread and ask the taskbars' thread for everything XAML.

static int g_failed;
#define CHECK(x) ((x) ? (void)0 : (void)(g_failed++, printf("FAIL line %d: %s\n", __LINE__, #x), fflush(stdout)))

static HWND g_ui;
static LRESULT CALLBACK UiProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_APP) return (*(std::function<void()>*)lp)(), 0;
    return DefWindowProcW(w, m, wp, lp);
}
static void Ui(const std::function<void()>& f) { SendMessageW(g_ui, WM_APP, 0, (LPARAM)&f); }

// Every value the DLL could have touched, as text.
static void Dump(const DependencyObject& o, std::wstring path, std::wstring& out)
{
    const auto unset = DependencyProperty::UnsetValue();
    const auto e = o.try_as<FrameworkElement>();
    path += L"/" + std::wstring(winrt::get_class_name(o));
    if (e) path += L"#" + std::wstring(e.Name());
    out += path;
    const auto add = [&](const wchar_t* name, const DependencyProperty& p) {
        const auto v = o.ReadLocalValue(p);
        if (v == unset) return;
        wchar_t s[200];
        const auto hex = [](winrt::Windows::UI::Color c) { return (unsigned)c.A << 24 | (unsigned)c.R << 16 | (unsigned)c.G << 8 | c.B; };
        if (!v) swprintf_s(s, L" %s=null", name);
        else if (const auto d = v.try_as<double>()) swprintf_s(s, L" %s=%g", name, *d);
        else if (const auto t = v.try_as<Thickness>()) swprintf_s(s, L" %s=%g,%g,%g,%g", name, t->Left, t->Top, t->Right, t->Bottom);
        else if (const auto x = v.try_as<winrt::Windows::Foundation::Point>()) swprintf_s(s, L" %s=%g,%g", name, x->X, x->Y);
        else if (const auto w = v.try_as<winrt::Windows::UI::Text::FontWeight>()) swprintf_s(s, L" %s=%u", name, w->Weight);
        else if (const auto vis = v.try_as<Visibility>()) swprintf_s(s, L" %s=%d", name, (int)*vis);
        else if (const auto a = v.try_as<AcrylicBrush>()) swprintf_s(s, L" %s=acrylic %08X %g %g %08X", name, hex(a.TintColor()), a.TintOpacity(), a.TintLuminosityOpacity().Value(), hex(a.FallbackColor()));
        else if (const auto c = v.try_as<SolidColorBrush>()) swprintf_s(s, L" %s=solid %08X %g", name, hex(c.Color()), c.Opacity());
        else swprintf_s(s, L" %s=%s", name, winrt::get_class_name(v).c_str());
        out += s;
    };
    if (e) {
        add(L"Opacity", UIElement::OpacityProperty());
        add(L"Visibility", UIElement::VisibilityProperty());
        add(L"RenderTransform", UIElement::RenderTransformProperty());
        add(L"RenderTransformOrigin", UIElement::RenderTransformOriginProperty());
        add(L"Margin", FrameworkElement::MarginProperty());
        add(L"Width", FrameworkElement::WidthProperty());
        if (o.try_as<TextBlock>()) add(L"FontWeight", TextBlock::FontWeightProperty());
        if (o.try_as<Border>()) add(L"Background", Border::BackgroundProperty());
        if (o.try_as<Shapes::Rectangle>()) add(L"RadiusX", Shapes::Rectangle::RadiusXProperty()), add(L"RadiusY", Shapes::Rectangle::RadiusYProperty()), add(L"Fill", Shapes::Shape::FillProperty());
    }
    out += L"\n";
    for (int i = 0, n = VisualTreeHelper::GetChildrenCount(o); i < n; i++) Dump(VisualTreeHelper::GetChild(o, i), path, out);
}

static std::wstring DumpAll()
{
    std::wstring out;
    Ui([&] {
        for (TestBar& b : g_bars) Dump(b.root, L"", out);
        if (g_preview.source) Dump(g_preview.source.Content(), L"", out);
    });
    return out;
}

// The first line that differs.
static bool SameDump(const std::wstring& a, const std::wstring& b)
{
    if (a == b) return true;
    size_t i = 0;
    while (i < a.size() && i < b.size() && a[i] == b[i]) i++;
    const size_t start = i ? a.rfind(L'\n', i - 1) + 1 : 0;
    printf("  before: %ls\n  after:  %ls\n", a.substr(start, a.find(L'\n', i) - start).c_str(), b.substr(start, b.find(L'\n', i) - start).c_str());
    return false;
}

static int Plates(int bar)
{
    int n = 0;
    Ui([&] {
        const auto grid = g_bars[bar].frame.Children().GetAt(0).as<Grid>().Children().GetAt(0).as<Grid>().Children().GetAt(0).as<Grid>();
        for (const UIElement& e : grid.Children()) n += e.try_as<Border>() != nullptr;
    });
    return n;
}

static std::wstring g_dir;   // where the exe and the DLL are

static HANDLE Run(const std::wstring& dir, const wchar_t* args)
{
    std::wstring cmd = L"\"" + dir + L"\\TaskbarLite.exe\" " + args;
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    CHECK(CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi));
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

static int Exit(HANDLE p, DWORD ms = 60000)
{
    DWORD code = 999;
    if (WaitForSingleObject(p, ms) == WAIT_OBJECT_0) GetExitCodeProcess(p, &code);
    CloseHandle(p);
    return (int)code;
}

template <typename F> static bool Until(F&& f, int ms = 8000)
{
    for (int i = 0; i < ms / 20; i++) {
        if (f()) return true;
        Sleep(20);
    }
    return false;
}

static int State() { return (int)(INT_PTR)GetPropW(FindWindowW(TRAY_CLASS, nullptr), LITEBAR_STATE_PROPERTY); }
static HWND Tap() { return FindWindowW(TAP_WINDOW_CLASS, nullptr); }

static int TapModules()
{
    int n = 0;
    MODULEENTRY32W m = { sizeof m };
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    for (BOOL more = Module32FirstW(snap, &m); more; more = Module32NextW(snap, &m)) n += !_wcsicmp(m.szModule, L"TaskbarLiteTap.dll");
    CloseHandle(snap);
    return n;
}

using Settings = std::vector<std::pair<const wchar_t*, const wchar_t*>>;   // "section.key", value

static void Write(const Settings& s, const wchar_t* file = L"%APPDATA%\\LiteBar\\settings.ini")
{
    wchar_t path[MAX_PATH];
    ExpandEnvironmentStringsW(file, path, MAX_PATH);
    IniDoc d;
    IniInit(&d);
    for (const auto& [name, value] : s) {
        const std::wstring n = name;
        IniSet(&d, n.substr(0, n.find(L'.')).c_str(), n.substr(n.find(L'.') + 1).c_str(), value);
    }
    CHECK(IniSaveFile(&d, path));
    IniFree(&d);
}

// What the exe does when the DLL is in: one message, then the answer.
static double ApplyNow()
{
    const HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, TAP_READY_EVENT);
    ResetEvent(ready);
    LARGE_INTEGER a, b, f;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    PostMessageW(Tap(), TAP_APPLY, 0, 0);
    CHECK(WaitForSingleObject(ready, 5000) == WAIT_OBJECT_0);
    QueryPerformanceCounter(&b);
    CloseHandle(ready);
    return (b.QuadPart - a.QuadPart) * 1000. / f.QuadPart;
}

struct Usage { size_t memory; DWORD handles, gdi, user; };
static Usage Measure()
{
    PROCESS_MEMORY_COUNTERS_EX m = { sizeof m };
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&m, sizeof m);
    DWORD h;
    GetProcessHandleCount(GetCurrentProcess(), &h);
    return { m.PrivateUsage / 1024, h, GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS), GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS) };
}
static void Print(const char* what, Usage u) { printf("%-22s %6zu KB, %lu handles, %lu GDI, %lu USER\n", what, u.memory, u.handles, u.gdi, u.user), fflush(stdout); }

static const Settings kLooks[] = {
    { { L"bar.material", L"acrylic" } },
    { { L"bar.shape", L"floating" }, { L"apps.indicator", L"wide" } },
    { { L"bar.shape", L"islands" }, { L"bar.material", L"tinted" }, { L"clock.semibold", L"true" } },
    { { L"bar.material", L"clear" }, { L"apps.indicator", L"dot" }, { L"clock.time_only", L"true" } },
    { { L"bar.material", L"solid" }, { L"preview.mode", L"color" }, { L"preview.color", L"#203040" } },
    { { L"bar.shape", L"islands" }, { L"bar.material", L"clear" }, { L"preview.mode", L"clear" } },
    { { L"bar.shape", L"floating" }, { L"bar.material", L"tinted" }, { L"bar.tint", L"#D13438" }, { L"bar.tint_strength", L"90" } },
};

static void AddButton(TestBar& b)
{
    b.row.Children().InsertAt(1, AppButton(L"#0078D4", L"&#xE8FC;", 1));
    Arrange(b);
}
static void RemoveButton(TestBar& b)
{
    g_released = b.row.Children().GetAt(1).as<FrameworkElement>();
    b.row.Children().RemoveAt(1);
    Arrange(b);
}

static void TestLoadAndUndo()
{
    const std::wstring before = DumpAll();
    Write({});
    CHECK(Exit(Run(g_dir, L"--apply")) == 0);   // Windows' look: nothing is loaded
    CHECK(!Tap() && !TapModules() && !State());

    Write(kLooks[1]);
    HANDLE exe = Run(g_dir, L"--apply --lited");
    CHECK(Until([] { return State() == LITEBAR_STATE_APPLIED; }));
    Sleep(300);
    CHECK(Plates(0) == 1 && Plates(1) == 1 && Plates(2) == 1);
    CHECK(DumpAll() != before);

    Write(kLooks[2]);
    LARGE_INTEGER a, b, f;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    const HANDLE second = Run(g_dir, L"--apply --lited");
    CHECK(Until([] { return Plates(0) == 2; }));
    QueryPerformanceCounter(&b);
    printf("a changed setting shows after %.0f ms, the start of the exe included\n", (b.QuadPart - a.QuadPart) * 1000. / f.QuadPart);
    CHECK(Exit(second, 2000) == 0);   // the first run still guards, so this one is done at once
    CHECK(Plates(1) == 2 && Plates(2) == 2);

    // A new button and a hover preview get the look by themselves.
    Ui([] { for (int i = 0; i < 4; i++) AddButton(g_bars[2]); });
    Write({ { L"preview.mode", L"color" }, { L"preview.color", L"#203040" }, { L"apps.indicator", L"dot" } });
    ApplyNow();
    Ui([] { MakePreview(-20000, 600); });
    CHECK(Until([] {
        bool painted = false;
        Ui([&] { painted = g_preview.source.Content().as<Grid>().Children().GetAt(0).as<Grid>().Children().GetAt(0).as<Border>().Background() != nullptr; });
        return painted;
    }));
    Ui([] {
        for (int i = 0; i < 4; i++) RemoveButton(g_bars[2]);
        g_preview.source.Close();
        g_preview.source = nullptr;
        DestroyWindow(g_preview.window);
    });
    CHECK(Until([] { bool gone; Ui([&] { gone = !g_released.get(); }); return gone; }));   // the diagnostics let go of it

    CHECK(Exit(Run(g_dir, L"--off")) == 0);
    CHECK(!Tap() && !TapModules() && !State());
    CHECK(SameDump(before, DumpAll()));
    CHECK(Exit(exe) == 0);
}

static void TestRounds(int rounds)
{
    Write(kLooks[0]);
    HANDLE exe = Run(g_dir, L"--apply");
    CHECK(Until([] { return State() != 0; }));
    CloseHandle(exe);
    Write({});
    ApplyNow();
    const std::wstring before = DumpAll();
    Usage early = {};
    double slowest = 0, sum = 0;
    for (int i = 1; i <= rounds; i++) {
        Write({ { L"appearance.theme", i % 3 ? L"windows" : L"oled" } }, L"%APPDATA%\\LiteShell\\settings.ini");
        Write(kLooks[i % _countof(kLooks)]);
        const double ms = ApplyNow();
        slowest = max(slowest, ms), sum += ms;
        TestBar& b = g_bars[i % 3];
        Ui([&] { AddButton(b); });
        if (i % 5 == 0) SetWindowPos(b.window, nullptr, 0, 0, 900 + i % 400, 48, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (i % 7 == 0) SendNotifyMessageW(Tap(), WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet");
        Sleep(15);
        Ui([&] { RemoveButton(b); });
        Write({});
        ApplyNow();
        if (i % 50 == 0 && !SameDump(before, DumpAll())) { CHECK(!"the values differ"); break; }
        if (i == rounds / 5) Sleep(500), early = Measure(), Print("after a fifth", early);
    }
    Sleep(500);
    const Usage late = Measure();
    Print("after all rounds", late);
    printf("apply: %.1f ms on average, %.1f ms at worst, with 3 taskbars\n", sum / rounds, slowest);
    CHECK(slowest < 100);
    CHECK(late.memory < early.memory + 1500);
    CHECK(late.handles <= early.handles + 5 && late.gdi <= early.gdi + 2 && late.user <= early.user + 2);
    for (TestBar& b : g_bars) SetWindowPos(b.window, nullptr, 0, 0, 1100, 48, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    CHECK(SameDump(before, DumpAll()));
    CHECK(Exit(Run(g_dir, L"--off")) == 0);
    CHECK(!TapModules());
}

// Another XAML thread with a window of its own, as explorer has several.
static DWORD WINAPI SecondThread(void* cleanUp)
{
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    const auto manager = WindowsXamlManager::InitializeForCurrentThread();
    TestBar b;
    MakeBar(b, L"LiteBarTest.Preview", -20000, 900, 600, 48);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        if (m.message == WM_APP + 1) { Arrange(b); if (b.row.Children().Size() > 2) RemoveButton(b); else AddButton(b); }
        if (m.message == WM_APP + 2) break;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    b.source.Close();
    DestroyWindow(b.window);
    if (cleanUp) {   // XAML leaves through the message loop
        manager.Close();
        for (int i = 0; i < 100; i++, Sleep(10)) while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    }
    return 0;
}

static void TestReload(int times)
{
    DWORD id;
    const HANDLE thread = CreateThread(nullptr, 0, SecondThread, (void*)1, 0, &id);
    Sleep(1500);
    const std::wstring before = DumpAll();
    Write(kLooks[2]);
    Usage early = {};
    for (int i = 1; i <= times; i++) {
        CloseHandle(Run(g_dir, L"--apply"));
        if (!Until([] { return Plates(0) == 2; })) { CHECK(!"it did not load"); break; }
        PostThreadMessageW(id, WM_APP + 1, 0, 0);
        CHECK(Exit(Run(g_dir, L"--off")) == 0);
        if (TapModules()) { CHECK(!"it did not unload"); break; }
        if (i == times / 4) Sleep(500), early = Measure(), Print("after a quarter", early);
    }
    Sleep(500);
    const Usage late = Measure();
    Print("after all reloads", late);
    CHECK(late.handles <= early.handles + 10);
    CHECK(SameDump(before, DumpAll()));
    PostThreadMessageW(id, WM_APP + 2, 0, 0);
    CHECK(WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0);
}

// The same files with another build mark, in a folder next to ours.
static std::wstring OtherBuild()
{
    const std::wstring dir = g_dir + L"\\other", dll = dir + L"\\TaskbarLiteTap.dll";
    CreateDirectoryW(dir.c_str(), nullptr);
    CopyFileW((g_dir + L"\\TaskbarLite.exe").c_str(), (dir + L"\\TaskbarLite.exe").c_str(), FALSE);
    CHECK(CopyFileW((g_dir + L"\\TaskbarLiteTap.dll").c_str(), dll.c_str(), FALSE));
    const HANDLE f = CreateFileW(dll.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    LONG nt = 0;
    DWORD n, mark = 12345;
    SetFilePointer(f, 0x3C, nullptr, FILE_BEGIN);
    ReadFile(f, &nt, 4, &n, nullptr);
    SetFilePointer(f, nt + 8, nullptr, FILE_BEGIN);
    WriteFile(f, &mark, 4, &n, nullptr);
    CloseHandle(f);
    return dir;
}

static void TestOtherBuilds()
{
    const std::wstring other = OtherBuild(), before = DumpAll();
    // One that cannot leave, as NeonBar's: never a second copy.
    const HMODULE old = LoadLibraryW((other + L"\\TaskbarLiteTap.dll").c_str());
    Write(kLooks[1]);
    CHECK(Exit(Run(g_dir, L"--apply")) == 2);
    CHECK(State() == LITEBAR_STATE_NEEDS_RESTART && TapModules() == 1 && !Plates(0));
    CHECK(Exit(Run(g_dir, L"--off")) == 2);
    CHECK(!State());
    FreeLibrary(old);

    // One of ours, before an update: it makes room.
    CloseHandle(Run(other, L"--apply"));
    CHECK(Until([] { return Plates(0) == 1; }));
    CloseHandle(Run(g_dir, L"--apply"));
    CHECK(Until([] { return TapModules() == 1 && GetModuleHandleW((g_dir + L"\\TaskbarLiteTap.dll").c_str()) && State() == LITEBAR_STATE_APPLIED; }));
    CHECK(Exit(Run(g_dir, L"--off")) == 0);
    CHECK(SameDump(before, DumpAll()));
}

static void TestProbe()
{
    const std::wstring before = DumpAll();
    CHECK(Exit(Run(g_dir, L"--probe"), 60000) == 0);
    CHECK(!TapModules() && !State());
    CHECK(SameDump(before, DumpAll()));
    wchar_t path[MAX_PATH + 32];
    GetTempPathW(MAX_PATH, path);
    wcscat_s(path, PROBE_FILE);
    FILE* f = nullptr;
    _wfopen_s(&f, path, L"rb");
    std::string all;
    for (int c; f && (c = fgetc(f)) != EOF;) all += (char)c;
    if (f) fclose(f);
    CHECK(all.find("taskbar 3:") != std::string::npos && all.find("inside the buttons' row") != std::string::npos &&
          all.find("beside the buttons' row") != std::string::npos && all.find("LayoutUpdated in 10 seconds") != std::string::npos);
}

// A XAML thread that ended without cleaning up: Windows' part of the attaching then never returns, and it may or may not
// have reported our bars before. Off has to be off all the same. Last, because this process never recovers from it.
static void TestDeadThread()
{
    const std::wstring before = DumpAll();
    DWORD id;
    const HANDLE thread = CreateThread(nullptr, 0, SecondThread, nullptr, 0, &id);
    Sleep(1000);
    PostThreadMessageW(id, WM_APP + 2, 0, 0);
    CHECK(WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0);
    Write(kLooks[1]);
    const HANDLE exe = Run(g_dir, L"--apply");
    Until([] { return State() != 0; }, 15000);
    const bool styled = State() == LITEBAR_STATE_APPLIED;
    printf("with a dead XAML thread the look is %s\n", styled ? "on" : "waiting for a restart"), fflush(stdout);
    CHECK(styled ? Plates(0) == 1 : State() == LITEBAR_STATE_NEEDS_RESTART);
    CHECK(Exit(Run(g_dir, L"--off")) == 2);
    CHECK(!State() && SameDump(before, DumpAll()));
    if (styled) {   // and on again, with the DLL that could not leave
        CloseHandle(Run(g_dir, L"--apply"));
        CHECK(Until([] { return State() == LITEBAR_STATE_APPLIED && Plates(0) == 1; }));
        CHECK(Exit(Run(g_dir, L"--off")) == 2);
        CHECK(!State() && SameDump(before, DumpAll()));
    }
    CHECK(Exit(exe) == (styled ? 0 : 2));
}

// The user is told through Lited's window.
static std::wstring g_told;
static LRESULT CALLBACK LitedProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m != WM_COPYDATA) return DefWindowProcW(w, m, wp, lp);
    g_told = ((const LiteSnipNotify*)((const COPYDATASTRUCT*)lp)->lpData)->text;
    return 1;
}

// explorer ends with this code right after an apply. Returns whether LiteBar stayed on.
static bool Survives(DWORD code)
{
    Write({ { L"general.enabled", L"true" }, { L"bar.shape", L"floating" } });
    g_told.clear();
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(self) + L"\" --sit";
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION explorer, again;
    CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &explorer);
    CHECK(Until([] { return FindWindowW(TRAY_CLASS, nullptr) != nullptr; }));
    const HANDLE exe = Run(g_dir, L"--apply");
    CHECK(Until([] { return State() != 0; }));
    TerminateProcess(explorer.hProcess, code);
    CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &again);   // Windows starts a new one
    MSG m;
    while (MsgWaitForMultipleObjects(1, &exe, FALSE, 40000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    CHECK(Exit(exe, 0) == (code >= 0x80000000 ? 4 : 0));
    wchar_t path[MAX_PATH];
    ExpandEnvironmentStringsW(L"%APPDATA%\\LiteBar\\settings.ini", path, MAX_PATH);
    IniDoc d;
    IniInit(&d);
    IniLoadFile(&d, path);
    bool on = false;
    CHECK(IniGetBool(&d, L"general", L"enabled", &on));
    IniFree(&d);
    if (!on) {   // and it stays off
        CHECK(Exit(Run(g_dir, L"--apply")) == 0);
        CHECK(!Tap());
    }
    TerminateProcess(again.hProcess, 0);
    WaitForSingleObject(again.hProcess, 5000);
    CloseHandle(explorer.hProcess), CloseHandle(explorer.hThread), CloseHandle(again.hProcess), CloseHandle(again.hThread);
    return on;
}

static void TestGuard()
{
    CreateWindowExW(0, TAP_NAME(L"Lited"), L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    CHECK(!Survives(0xC0000005) && g_told.find(L"LiteBar is off") != std::wstring::npos);
    CHECK(Survives(1) && g_told.empty());   // a restart the user asked for
}

static int g_rounds = 500;
static DWORD WINAPI TestThread(void*)
{
    Sleep(1500);
    TestLoadAndUndo();
    puts("load, change, undo, unload: done"), fflush(stdout);
    TestRounds(g_rounds);
    TestReload(40);
    TestOtherBuilds();
    puts("other builds: done"), fflush(stdout);
    TestProbe();
    puts("probe: done"), fflush(stdout);
    TestDeadThread();
    PostMessageW(g_bars[0].window, WM_CLOSE, 0, 0);
    return 0;
}

// ---- the picture behind the bars, for --show

static LRESULT CALLBACK BackProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_CLOSE) return PostQuitMessage(0), 0;
    if (m != WM_PAINT) return DefWindowProcW(w, m, wp, lp);
    PAINTSTRUCT ps;
    const HDC dc = BeginPaint(w, &ps);
    RECT r;
    GetClientRect(w, &r);
    Gdiplus::Graphics g(dc);
    Gdiplus::Image image(g_light ? L"C:\\Windows\\Web\\Wallpaper\\Windows\\img0.jpg" : L"C:\\Windows\\Web\\Wallpaper\\Windows\\img19.jpg");
    if (image.GetLastStatus() == Gdiplus::Ok) {
        const float scale = max(r.right / (float)image.GetWidth(), r.bottom / (float)image.GetHeight());
        g.DrawImage(&image, 0.f, 0.f, image.GetWidth() * scale, image.GetHeight() * scale);
    } else {
        Gdiplus::LinearGradientBrush b(Gdiplus::Point(0, 0), Gdiplus::Point(r.right, r.bottom), Gdiplus::Color(255, 0, 90, 158), Gdiplus::Color(255, 200, 80, 120));
        g.FillRectangle(&b, 0, 0, r.right, r.bottom);
    }
    EndPaint(w, &ps);
    return 0;
}

// Windows' light mode for this process only: its own HKEY_CURRENT_USER.
static void FakeLightMode()
{
    HKEY root, key;
    const DWORD one = 1;
    RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\LiteBarTest", 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr, &root, nullptr);
    RegCreateKeyExW(root, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr, &key, nullptr);
    for (const wchar_t* name : { L"SystemUsesLightTheme", L"AppsUseLightTheme", L"EnableTransparency" }) RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE*)&one, sizeof one);
    RegCloseKey(key);
    RegOverridePredefKey(HKEY_CURRENT_USER, root);
}

int wmain(int argc, wchar_t** argv)
{
    const std::wstring mode = argc > 1 ? argv[1] : L"--test";
    if (argc > 2) g_rounds = max(5, _wtoi(argv[2])), g_light = !wcscmp(argv[2], L"light");
    const HINSTANCE self = GetModuleHandleW(nullptr);
    const std::pair<const wchar_t*, WNDPROC> classes[] = { { TRAY_CLASS, BarProc }, { SECONDARY_TRAY_CLASS, BarProc }, { L"LiteBarTest.Preview", BarProc },
                                                           { L"LiteBarTest.Ui", UiProc }, { TAP_NAME(L"Lited"), LitedProc }, { L"LiteBarTest.Back", BackProc } };
    for (const auto& [name, proc] : classes) {
        WNDCLASSW c = {};
        c.lpfnWndProc = proc, c.hInstance = self, c.lpszClassName = name, c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&c);
    }
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    g_dir.resize(g_dir.rfind(L'\\'));

    if (mode == L"--test") {
        const std::wstring data = g_dir + L"\\appdata";
        for (const wchar_t* sub : { L"", L"\\LiteBar", L"\\LiteShell" }) CreateDirectoryW((data + sub).c_str(), nullptr);
        SetEnvironmentVariableW(L"APPDATA", data.c_str());
        TestGuard();   // needs a process of its own to kill, so before our bars exist
        puts("crash guard: done"), fflush(stdout);
    }
    if (g_light) FakeLightMode();
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    const auto manager = WindowsXamlManager::InitializeForCurrentThread();
    ULONG_PTR gdiplus = 0;
    if (mode == L"--show") {
        Gdiplus::GdiplusStartupInput in;
        Gdiplus::GdiplusStartup(&gdiplus, &in, nullptr);
        CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"LiteBarTest.Back", L"", WS_POPUP | WS_VISIBLE, 200, 200, 1200, 420, nullptr, nullptr, self, nullptr);
        MakeBars(200, 232, 1200, 84);
        MakePreview(230, 480);
    } else {
        MakeBars(-20000, 100, 1100, 100);
    }
    if (mode == L"--test") {
        g_ui = CreateWindowExW(0, L"LiteBarTest.Ui", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, self, nullptr);
        CloseHandle(CreateThread(nullptr, 0, TestThread, nullptr, 0, nullptr));
    }
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (mode == L"--test") printf(g_failed ? "%d FAILED\n" : "ALL PASSED\n", g_failed);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), g_failed);   // XAML islands take their time to close
}
