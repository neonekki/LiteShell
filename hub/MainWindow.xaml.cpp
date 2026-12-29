#include "pch.h"
#include "MainWindow.xaml.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif
#if __has_include("MainWindow.xaml.g.hpp")
#include "MainWindow.xaml.g.hpp"
#endif

#include <commctrl.h>
#include <microsoft.ui.xaml.window.h>
#include "ExplorerService.h"
#include "Search.h"

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media;
using namespace Microsoft::UI::Xaml::Media::Animation;
using Windows::Foundation::IInspectable;

extern int g_startPage;   // --page, or -1

static LiteShellHub::implementation::MainWindow* g_window;

static UINT Message(const wchar_t* name) { return RegisterWindowMessageW(name); }

static double Now()   // ms since the process was started
{
    FILETIME made, unused, now;
    GetProcessTimes(GetCurrentProcess(), &made, &unused, &unused, &unused);
    GetSystemTimePreciseAsFileTime(&now);
    auto ticks = [](FILETIME const& f) { return ULONGLONG(f.dwHighDateTime) << 32 | f.dwLowDateTime; };
    return double(ticks(now) - ticks(made)) / 10000;
}

namespace winrt::LiteShellHub::implementation
{
    MainWindow::MainWindow()
    {
        InitializeComponent();
        g_window = this;
        check_hresult(try_as<IWindowNative>()->get_WindowHandle(&hwnd));
        SetWindowSubclass(hwnd, WindowProc, 1, reinterpret_cast<DWORD_PTR>(this));
        for (WPARAM size : { ICON_SMALL, ICON_BIG }) {
            const int px = GetSystemMetricsForDpi(size == ICON_BIG ? SM_CXICON : SM_CXSMICON, GetDpiForWindow(hwnd));
            SendMessageW(hwnd, WM_SETICON, size, LPARAM(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, px, px, LR_SHARED)));
        }

        WorkerStart();
        ApplyLook();
        InitializeTitleBar();
        InitializeNavigation();
        InitializeSearch();
        Place();

        m_startMissing = DispatcherQueue().CreateTimer();
        m_startMissing.Interval(std::chrono::seconds(5));
        m_startMissing.IsRepeating(false);
        m_startMissing.Tick([this](auto&&, auto&&) {
            startGaveUp = true;
            Tell(&HubPage::onStatus);
        });

        Activated([this](IInspectable const&, WindowActivatedEventArgs const& e) {
            if (closed) return;   // it is raised while the window closes too
            const bool front = e.WindowActivationState() != WindowActivationState::Deactivated;
            if (front && m_page) {
                InvalidateSettings();
                RefreshWallpaper();
                RefreshStatus();
            }
            if (m_page)
                for (auto const& f : m_page->onFront) f(front);
        });
        Closed([this](IInspectable const&, WindowEventArgs const&) {
            SavePlace();
            closed = true;
            m_page = nullptr;
            WorkerStop();
        });
        // The first page is there before the first frame, and everything that can wait comes after it.
        m_rendered = CompositionTarget::Rendered([this](IInspectable const&, RenderedEventArgs const&) {
            if (!Host().IsLoaded()) return;
            CompositionTarget::Rendered(m_rendered);
            FirstFrame();
        });

        const Settings suite(kSuite);
        const int last = _wtoi(suite.Get(L"hub", L"page", L"0").c_str());
        const int page = g_startPage >= 0 ? g_startPage : last;
        if (g_startPage <= LITE_PAGE_HOME && suite.Get(L"hub", L"welcome", L"").empty()) Welcome();
        else Go(page >= LITE_PAGE_HOME && page <= LITE_PAGE_SYSTEM ? page : LITE_PAGE_HOME);
    }

    void MainWindow::FirstFrame()
    {
        wchar_t text[64];
        swprintf_s(text, L"first frame after %.0f ms", Now());
        Log(text);
        RefreshStatus();
        CheckForUpdate();
    }

    // ---- the window

    LRESULT CALLBACK MainWindow::WindowProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR self)
    {
        static const UINT page = Message(LITE_HUB_PAGE_MESSAGE), changed = Message(LITED_CHANGED_MESSAGE);
        auto* const w = reinterpret_cast<MainWindow*>(self);
        if (msg == WM_NCDESTROY) {
            RemoveWindowSubclass(h, WindowProc, id);
        } else if (w->closed) {
        } else if (msg == page && wp <= LITE_PAGE_SYSTEM) {
            w->Go(int(wp));
            return 0;
        } else if (msg == changed) {
            SuiteStatus s = w->status;
            s.lited = LRESULT(wp);
            s.bar = ReadBarState();
            w->SetStatus(s);
            return 0;
        } else if (msg == WM_GETMINMAXINFO) {
            const UINT dpi = GetDpiForWindow(h);
            reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = { MulDiv(500, dpi, 96), MulDiv(400, dpi, 96) };
            return 0;
        } else if (LiteLookChanged(msg, wp, lp)) {
            RefreshWallpaper();
            w->ApplyLook();
        }
        return DefSubclassProc(h, msg, wp, lp);
    }

    // Where it was last time. Windows moves a place that is on no monitor any more.
    void MainWindow::Place()
    {
        WINDOWPLACEMENT p{ sizeof p };
        RECT& r = p.rcNormalPosition;
        if (swscanf_s(Settings(kSuite).Get(L"hub", L"window", L"").c_str(), L"%ld,%ld,%ld,%ld,%u", &r.left, &r.top, &r.right, &r.bottom, &p.showCmd) != 5 ||
            r.right - r.left < 200 || r.bottom - r.top < 200) {
            const double scale = GetDpiForWindow(hwnd) / 96.;
            AppWindow().Resize({ int(1100 * scale), int(750 * scale) });
            return;
        }
        p.showCmd = p.showCmd == SW_SHOWMAXIMIZED ? SW_SHOWMAXIMIZED : SW_HIDE;
        const UINT dpi = GetDpiForWindow(hwnd);
        SetWindowPlacement(hwnd, &p);
        if (GetDpiForWindow(hwnd) != dpi) SetWindowPlacement(hwnd, &p);   // it was resized for the other monitor's scale
    }

    void MainWindow::SavePlace()
    {
        WINDOWPLACEMENT p{ sizeof p };
        if (!GetWindowPlacement(hwnd, &p)) return;
        const RECT& r = p.rcNormalPosition;
        const bool maximized = p.showCmd == SW_SHOWMAXIMIZED || (p.showCmd == SW_SHOWMINIMIZED && (p.flags & WPF_RESTORETOMAXIMIZED));
        wchar_t text[96];
        swprintf_s(text, L"%ld,%ld,%ld,%ld,%u", r.left, r.top, r.right, r.bottom, maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
        Save(kSuite, L"hub", L"window", text);
        if (m_page) Save(kSuite, L"hub", L"page", std::to_wstring(m_page->id));
    }

    void MainWindow::ApplyLook()
    {
        LookLoad();
        const LiteLook& look = Look();
        // Only OLED black differs from Windows' mode. Light first when nothing changes: open controls then read the new colors.
        RootGrid().RequestedTheme(look.oled ? ElementTheme::Dark : ElementTheme::Default);
        AppWindow().TitleBar().PreferredTheme(look.oled ? Microsoft::UI::Windowing::TitleBarTheme::Dark : Microsoft::UI::Windowing::TitleBarTheme::UseDefaultAppMode);
        const std::wstring material = Settings(kSuite).Get(SchemaItem(kSuite, L"hub", L"material"));
        const std::wstring blur = Settings(kSuite).Get(SchemaItem(kSuite, L"appearance", L"blur_strength"));
        const std::wstring key = material + (look.oled ? L"+" : L"-") + (look.light ? L"L" : L"D") + L":" + blur;
        if (key != m_material) {
            m_material = key;
            SystemBackdrop(MakeBackdrop(material));
            SolidBack().Visibility(material == L"solid" ? Visibility::Visible : Visibility::Collapsed);
        }
        Tell(&HubPage::onLook);
    }

    // ---- title bar and navigation

    void MainWindow::InitializeTitleBar()
    {
        ExtendsContentIntoTitleBar(true);
        SetTitleBar(AppBar());
        AppWindow().TitleBar().PreferredHeightOption(Microsoft::UI::Windowing::TitleBarHeightOption::Tall);

        // The icon's own picture is a PNG inside the exe.
        HMODULE self = GetModuleHandleW(nullptr);
        if (HRSRC group = FindResourceW(self, MAKEINTRESOURCEW(1), RT_GROUP_ICON)) {
            const int id = LookupIconIdFromDirectoryEx(static_cast<BYTE*>(LockResource(LoadResource(self, group))), TRUE, 48, 48, LR_DEFAULTCOLOR);
            if (HRSRC picture = FindResourceW(self, MAKEINTRESOURCEW(id), RT_ICON)) {
                const auto* bytes = static_cast<const uint8_t*>(LockResource(LoadResource(self, picture)));
                Windows::Storage::Streams::InMemoryRandomAccessStream stream;
                Windows::Storage::Streams::DataWriter writer(stream);
                writer.WriteBytes({ bytes, bytes + SizeofResource(self, picture) });
                Imaging::BitmapImage image;
                writer.StoreAsync().Completed([stream, image, ui = DispatcherQueue()](auto&&, auto&&) {
                    ui.TryEnqueue([stream, image] {
                        stream.Seek(0);
                        image.SetSourceAsync(stream);
                    });
                });
                writer.DetachStream();
                ImageIconSource icon;
                icon.ImageSource(image);
                AppBar().IconSource(icon);
            }
        }

        AppBar().PaneToggleRequested([this](TitleBar const&, IInspectable const&) { Nav().IsPaneOpen(!Nav().IsPaneOpen()); });
        AppBar().BackRequested([this](TitleBar const&, IInspectable const&) { if (!m_back.empty()) Go(m_back.back(), L"", true); });
        AppBar().SizeChanged([this](IInspectable const&, SizeChangedEventArgs const& e) {
            const double width = e.NewSize().Width;
            const bool narrow = width < 640;   // no room for the title and the search box
            Search().Width(std::clamp(width - (narrow ? 346 : 410), 130., 515.));
            VisualStateManager::GoToState(AppBar(), narrow ? L"Compact" : L"Expanded", false);
        });
        auto key = [this](Windows::System::VirtualKey k, Windows::System::VirtualKeyModifiers m, auto act) {
            Input::KeyboardAccelerator a;
            a.Key(k);
            a.Modifiers(m);
            a.Invoked([act](Input::KeyboardAccelerator const&, Input::KeyboardAcceleratorInvokedEventArgs const& e) {
                act();
                e.Handled(true);
            });
            RootGrid().KeyboardAccelerators().Append(a);
        };
        auto back = [this] { if (!m_back.empty()) Go(m_back.back(), L"", true); };
        key(Windows::System::VirtualKey::Left, Windows::System::VirtualKeyModifiers::Menu, back);
        key(Windows::System::VirtualKey::GoBack, Windows::System::VirtualKeyModifiers::None, back);
        for (auto k : { Windows::System::VirtualKey::F, Windows::System::VirtualKey::E })
            key(k, Windows::System::VirtualKeyModifiers::Control, [this] { Search().Focus(FocusState::Keyboard); });
        RootGrid().KeyboardAcceleratorPlacementMode(Input::KeyboardAcceleratorPlacementMode::Hidden);
        RootGrid().PointerPressed([this, back](IInspectable const&, Input::PointerRoutedEventArgs const& e) {
            if (e.GetCurrentPoint(RootGrid()).Properties().IsXButton1Pressed()) back();
        });
    }

    void MainWindow::InitializeNavigation()
    {
        int page = LITE_PAGE_HOME;   // in the order of LiteHubPage
        for (auto const& i : Nav().MenuItems()) {
            auto item = i.as<NavigationViewItem>();
            item.Tag(box_value(page));
            if (HubApp const* app = AppByPage(page); app && !Installed(*app)) item.Visibility(Visibility::Collapsed);
            ++page;
        }
        SystemItem().Tag(box_value(page));
        Nav().SelectionChanged([this](NavigationView const&, NavigationViewSelectionChangedEventArgs const& e) {
            if (m_selecting) return;
            if (auto item = e.SelectedItem().try_as<NavigationViewItem>()) Go(unbox_value<int>(item.Tag()));
        });
        Nav().DisplayModeChanged([this](NavigationView const&, NavigationViewDisplayModeChangedEventArgs const& e) {
            AppBar().IsPaneToggleButtonVisible(e.DisplayMode() != NavigationViewDisplayMode::Expanded);
        });
    }

    void MainWindow::SelectItem(int page)
    {
        m_selecting = true;
        if (page == LITE_PAGE_SYSTEM) Nav().SelectedItem(SystemItem());
        else Nav().SelectedItem(Nav().MenuItems().GetAt(uint32_t(page)));
        m_selecting = false;
    }

    void MainWindow::Go(int page, std::wstring const& setting, bool back)
    {
        bool redirected = false;
        if (HubApp const* app = AppByPage(page); app && !Installed(*app)) {
            page = LITE_PAGE_HOME;
            redirected = true;
        }
        if (!m_page || page != m_page->id) {
            if (back) m_back.pop_back();
            else if (m_page) m_back.push_back(m_page->id);
            if (m_page) RefreshStatus();   // nobody tells when Lited is gone
            Swap(MakePage(page));
            SelectItem(page);
            AppBar().IsBackButtonEnabled(!m_back.empty());
        }
        if (!redirected && !setting.empty()) m_page->Show(setting);
    }

    // The page's standard entrance: up and in.
    void MainWindow::Swap(std::shared_ptr<HubPage> page)
    {
        const bool first = !m_page;
        if (m_page)
            for (auto const& f : m_page->onFront) f(false);
        m_page = std::move(page);
        const auto root = m_page->root;
        if (!first && Look().animations) {
            TranslateTransform move;
            root.RenderTransform(move);
            Storyboard board;
            DoubleAnimationUsingKeyFrames slide;
            for (auto const& [ms, y] : { std::pair{ 0, 40. }, std::pair{ 250, 0. } }) {
                SplineDoubleKeyFrame k;
                KeySpline curve;
                curve.ControlPoint1({ 0, 0 });
                curve.ControlPoint2({ 0, 1 });
                k.KeySpline(curve);
                k.KeyTime(KeyTimeHelper::FromTimeSpan(std::chrono::milliseconds(ms)));
                k.Value(y);
                slide.KeyFrames().Append(k);
            }
            Storyboard::SetTarget(slide, move);
            Storyboard::SetTargetProperty(slide, L"Y");
            DoubleAnimation fade;
            fade.From(0.);
            fade.To(1.);
            fade.Duration(DurationHelper::FromTimeSpan(std::chrono::milliseconds(83)));
            Storyboard::SetTarget(fade, root);
            Storyboard::SetTargetProperty(fade, L"Opacity");
            board.Children().Append(slide);
            board.Children().Append(fade);
            board.Begin();
        }
        Host().Content(root);
    }

    // Shown once, instead of the first page.
    void MainWindow::Welcome()
    {
        Save(kSuite, L"hub", L"welcome", L"shown");
        Nav().IsPaneVisible(false);
        Search().Visibility(Visibility::Collapsed);
        AppBar().IsBackButtonVisible(false);
        Swap(MakeWelcome([this] {
            // After the button's own event: its page goes away.
            OnUi([this] {
                Nav().IsPaneVisible(true);
                Search().Visibility(Visibility::Visible);
                AppBar().IsBackButtonVisible(true);
                Swap(MakePage(LITE_PAGE_HOME));
                SelectItem(LITE_PAGE_HOME);
            });
        }));
    }

    // ---- search

    void MainWindow::InitializeSearch()
    {
        Search().TextChanged([](AutoSuggestBox const& box, AutoSuggestBoxTextChangedEventArgs const& e) {
            if (e.Reason() == AutoSuggestionBoxTextChangeReason::UserInput) box.ItemsSource(SearchResults(box.Text().c_str()));
        });
        Search().QuerySubmitted([this](AutoSuggestBox const& box, AutoSuggestBoxQuerySubmittedEventArgs const& e) {
            IInspectable chosen = e.ChosenSuggestion();
            if (!chosen) {   // Enter without a choice takes the first
                const auto found = SearchResults(e.QueryText().c_str());
                if (found.Size()) chosen = found.GetAt(0);
            }
            const auto hit = SearchHit(chosen);
            if (!hit) return;
            box.Text(L"");
            box.ItemsSource(nullptr);
            Go(hit->page, hit->setting);
        });
    }

    // ---- what the pages show

    void MainWindow::Tell(std::vector<std::function<void()>> HubPage::* event)
    {
        if (const auto page = m_page)
            for (auto const& f : page.get()->*event) f();
    }

    void MainWindow::SetStatus(SuiteStatus const& now)
    {
        const bool same = now.lited == status.lited && now.bar == status.bar;
        status = now;
        // LiteStart restarts after a crash by itself; only when it stays away for a while has Lited given up.
        const bool missing = status.lited && (status.lited & LITED_STATUS_START_ENABLED) && !(status.lited & LITED_STATUS_START_RUNNING);
        if (!missing) m_startMissing.Stop();
        else if (!startGaveUp && !m_startMissing.IsRunning()) m_startMissing.Start();
        const bool recovered = startGaveUp && !missing;
        startGaveUp = startGaveUp && missing;
        if (!same || recovered) Tell(&HubPage::onStatus);
    }
}

// ---- Page.h's window functions

using LiteShellHub::implementation::MainWindow;

void GoTo(int page, std::wstring const& setting) { g_window->Go(page, setting); }
SuiteStatus const& Status() { return g_window->status; }
bool StartGaveUp() { return g_window->startGaveUp; }
UpdateState const& Updates() { return g_window->update; }
bool RestartingExplorer() { return g_window->restarting; }
HWND HubWindow() { return g_window->hwnd; }
void SuiteSaved() { g_window->ApplyLook(); }

void RefreshStatus()
{
    OnWorker([hwnd = g_window->hwnd] {
        const SuiteStatus s = ReadStatus(hwnd);
        OnUi([s] { g_window->SetStatus(s); });
    });
}

fire_and_forget CheckForUpdate(bool manual)
{
    auto window = g_window->get_strong();
    UpdateState& u = window->update;
    if (u.step == UpdateState::Checking || u.step == UpdateState::Installing) co_return;
    const long long nowSec = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    if (!manual) {
        const long long lastCheck = _wcstoi64(Settings(kSuite).Get(L"hub", L"last_update_check", L"0").c_str(), nullptr, 10);
        if (lastCheck > 0 && nowSec >= lastCheck && nowSec - lastCheck < 6 * 3600) co_return;
    }
    auto etag = std::make_shared<std::wstring>(u.step == UpdateState::Available ? L"" : Settings(kSuite).Get(L"hub", L"releases_etag", L""));
    u.step = UpdateState::Checking;
    window->Tell(&HubPage::onUpdate);
    auto found = std::make_shared<Update>();
    try {
        co_await FindUpdate(found, etag);
        u.step = found->version.empty() ? UpdateState::UpToDate : UpdateState::Available;
        if (!window->closed) {
            Save(kSuite, L"hub", L"last_update_check", std::to_wstring(nowSec));
            if (!etag->empty()) Save(kSuite, L"hub", L"releases_etag", *etag);
        }
    } catch (hresult_error const& e) {
        u.step = UpdateState::Failed;
        u.error = e.message();
        Log(L"update check: " + u.error);
    }
    if (window->closed) co_return;
    u.update = *found;
    window->UpdateBadge().Visibility(u.step == UpdateState::Available ? Visibility::Visible : Visibility::Collapsed);
    window->Tell(&HubPage::onUpdate);
}

fire_and_forget RunUpdate()
{
    auto window = g_window->get_strong();
    UpdateState& u = window->update;
    if (u.step == UpdateState::Installing || u.update.version.empty()) co_return;
    u.step = UpdateState::Installing;
    u.progress = 0;
    window->Tell(&HubPage::onUpdate);
    try {
        co_await InstallUpdate(u.update, [window](double progress) {
            window->update.progress = progress;
            window->Tell(&HubPage::onUpdate);
        });
        co_return;   // setup closes the Hub and opens it again
    } catch (hresult_error const& e) {
        u.step = UpdateState::Failed;
        u.error = e.message();
        Log(L"update: " + u.error);
    }
    if (!window->closed) window->Tell(&HubPage::onUpdate);
}

Windows::Foundation::IAsyncOperation<bool> Ask(std::wstring title, std::wstring text, std::wstring button)
{
    auto window = g_window->get_strong();
    ContentDialog ask;
    ask.XamlRoot(window->Content().XamlRoot());
    ask.RequestedTheme(window->Content().as<FrameworkElement>().ActualTheme());
    ask.Style(Named(L"DefaultContentDialogStyle"));
    ask.Title(box_value(title));
    ask.Content(box_value(text));
    ask.PrimaryButtonText(button);
    ask.CloseButtonText(L"Cancel");
    ask.DefaultButton(ContentDialogButton::Primary);
    try {
        co_return co_await ask.ShowAsync() == ContentDialogResult::Primary && !window->closed;
    } catch (hresult_error const&) {   // another question is open, or the window closed
        co_return false;
    }
}

fire_and_forget RestartExplorer()
{
    auto window = g_window->get_strong();
    if (window->restarting) co_return;
    if (!co_await Ask(L"Restart Explorer?", L"The taskbar, the desktop and open folders close and come back after a few seconds. Your other apps are not affected.", L"Restart"))
        co_return;
    if (window->restarting) co_return;
    window->restarting = true;
    window->Tell(&HubPage::onStatus);
    Log(L"restart explorer");
    OnWorker([] {
        const ExplorerRestartResult r = ExplorerService::RestartForCurrentSession();
        Log(r.message);
        OnUi([r] {
            g_window->restarting = false;
            g_window->Tell(&HubPage::onStatus);
            g_window->Say(r.ok ? InfoBarSeverity::Success : InfoBarSeverity::Error, r.message);
            RefreshStatus();
        });
    });
}
