// The pages, except System. Each is made when it opens.
#include "pch.h"
#include "Page.h"

#include <psapi.h>
#include <tlhelp32.h>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using Microsoft::UI::Xaml::Automation::AutomationProperties;
using Windows::Foundation::IInspectable;

static void Open(std::wstring const& what)
{
    ShellExecuteW(nullptr, L"open", what.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// ---- on and off

// Owned by the page; its handlers hold it weakly, as it holds the controls they belong to.
struct Switch {
    HubApp const* app;
    std::wstring description;
    Card card;
    ToggleSwitch toggle;
    Microsoft::UI::Dispatching::DispatcherQueueTimer patience{ nullptr };
    bool quiet = false;     // the switch is being set by code
    bool waiting = false;   // the app has not reported the change yet; Start may be asking for permission

    void Show()
    {
        const bool on = AppOn(*app, Status());
        if (waiting && toggle.IsOn() != on) return;
        waiting = false;
        patience.Stop();
        quiet = true;
        toggle.IsOn(on);
        quiet = false;
        card.Describe(description);
    }

    void Wait(int seconds)
    {
        waiting = true;
        patience.Interval(std::chrono::seconds(seconds));
        patience.Start();
    }
};

static void AddSwitch(HubPage& page, HubApp const& app, std::wstring const& title)
{
    auto s = std::make_shared<Switch>();
    s->app = &app;
    s->description = Schema(app).GetNamedString(L"description").c_str();
    s->toggle.IsOn(AppOn(app, Status()));
    AutomationProperties::SetName(s->toggle, title);
    s->card = MakeCard(L"E7E8", title, s->description, WithState(s->toggle));
    s->patience = page.root.DispatcherQueue().CreateTimer();
    s->patience.IsRepeating(false);
    s->patience.Tick([weak = std::weak_ptr(s)](auto&&, auto&&) {
        if (auto s = weak.lock()) s->waiting = false;
        RefreshStatus();
    });
    s->toggle.Toggled(page.Live([&page, &app, weak = std::weak_ptr(s)](IInspectable const& sender, RoutedEventArgs const&) {
        auto s = weak.lock();
        if (!s || s->quiet) return;
        const bool on = sender.as<ToggleSwitch>().IsOn();
        s->Wait(60);
        if (&app == &kStart) s->card.Describe(L"Windows may ask for permission");
        auto done = page.Live([&page, weak](bool ok) {
            if (auto s = weak.lock(); s && !ok) {
                s->waiting = false;
                page.Say(InfoBarSeverity::Error, L"LiteShell is not running, and it could not be started from " + InstallDir() + L".");
            }
            RefreshStatus();
        });
        OnWorker([&app, on, done] {
            const bool ok = StartLited() && Lited(on ? app.on : app.off);
            OnUi([done, ok] { done(ok); });
        });
    }));
    page.onStatus.push_back([s] { s->Show(); });
    // Back from the permission prompt: Lited reports a yes within moments, and never a no.
    page.onFront.push_back([s](bool front) {
        if (front && s->waiting) s->Wait(3);
    });
    page.Mark(std::wstring(app.id) + L".general.enabled", s->card);
    page.Add(s->card.root);
}

// ---- Start, Taskbar, Screenshots

static void AddStart(HubPage& page)
{
    page.AddPreview(Scene::Start);
    AddSwitch(page, kStart, L"Use LiteShell's Start menu");
    page.AddSchema(kStart);
    const Card used = MakeCard(L"E823", L"Most used apps", L"Forget which apps you open most", MakeButton(L"Clear", page.Live([&page] {
        OnWorker([live = page.Live([&page](bool ok) {
            if (ok) page.Say(InfoBarSeverity::Success, L"The list of most used apps is empty.");
            else page.Say(InfoBarSeverity::Error, L"Start is not running, so the list was not cleared.");
        })] {
            const bool ok = Lited(LITED_CMD_START_RESET_USED) != 0;
            OnUi([live, ok] { live(ok); });
        });
    })));
    page.Mark(L"litestart.used", used);
    page.Add(used.root);
    page.AddReset(kStart, L"Reset Start settings", L"Your pins stay");
}

static void AddTaskbar(HubPage& page)
{
    page.AddPreview(Scene::Taskbar);
    AddSwitch(page, kTaskbar, L"Use LiteShell's taskbar look");
    page.AddSchema(kTaskbar);
    const auto fix = MakeExpander(L"E90F", L"Troubleshooting", L"");
    Button restart = MakeButton(L"Restart", [] { RestartExplorer(); });
    const Card card = MakeCard(L"", L"Restart Explorer", L"The taskbar and open folders close for a few seconds. Other apps are not affected.", restart, true);
    AutomationProperties::SetName(restart, L"Restart Explorer");
    page.onStatus.push_back([restart] {
        restart.IsEnabled(!RestartingExplorer());
        restart.Content(box_value(RestartingExplorer() ? L"Restarting" : L"Restart"));
    });
    fix.rows.Children().Append(card.root);
    page.Mark(L"litebar.restart", card, fix.root);
    page.Add(fix.root);
    page.AddReset(kTaskbar, L"Reset taskbar settings", L"Back to Windows' own look");
}

static void AddScreenshots(HubPage& page)
{
    page.AddPreview(Scene::Screenshot);
    AddSwitch(page, kScreenshots, L"Use LiteShell for screenshots");
    const Card take = MakeCard(L"E722", L"Take a screenshot now", L"", MakeButton(L"Capture", page.Live([&page] {
        HideForCapture(HubWindow());
        OnWorker([hub = HubWindow(), failed = page.Live([&page] {
            page.Say(InfoBarSeverity::Warning, Status().lited ? L"Turn on LiteShell for screenshots first." : L"LiteShell is not running.");
        })] {
            if (!TakeScreenshot(hub)) OnUi(failed);
        });
    })));
    page.Mark(L"litesnip.take", take);
    page.Add(take.root);
    const Card folder = MakeCard(L"E838", L"Saved screenshots", L"", MakeButton(L"Open the folder", page.Live([&page] {
        const std::wstring path = ExpandPath(Settings(kScreenshots).Get(SchemaItem(kScreenshots, L"saving", L"folder")));
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
            page.Say(InfoBarSeverity::Informational, L"There is no saved screenshot yet. The folder is made with the first one.");
        else Open(path);
    })));
    page.Mark(L"litesnip.open", folder);
    page.Add(folder.root);
    page.AddSchema(kScreenshots);
    page.AddReset(kScreenshots, L"Reset screenshot settings", L"Your screenshots stay");
}

static std::shared_ptr<HubPage> MakeAppPage(HubApp const& app)
{
    auto page = std::make_shared<HubPage>(app.page, Schema(app).GetNamedString(L"name").c_str());
    if (!Installed(app)) {
        InfoBar bar;
        bar.IsClosable(false);
        bar.IsOpen(true);
        bar.Title(L"Not installed");
        bar.Message(L"This part was left out when LiteShell was installed. Run LiteShellSetup.exe again to add it.");
        page->Add(bar);
        return page;
    }
    page->ShowProblems();
    if (!Settings(app).readable) {
        InfoBar bar;
        bar.IsClosable(false);
        bar.IsOpen(true);
        bar.Severity(InfoBarSeverity::Error);
        bar.Title(L"The settings file cannot be read");
        bar.Message(L"Nothing is changed until you repair or delete " + SettingsFile(app));
        const std::wstring file = SettingsFile(app);
        bar.ActionButton(MakeButton(L"Open the file", [file] { Open(file); }));
        page->Add(bar);
        return page;
    }
    if (&app == &kStart) AddStart(*page);
    if (&app == &kTaskbar) AddTaskbar(*page);
    if (&app == &kScreenshots) AddScreenshots(*page);
    return page;
}

// ---- Appearance

static std::shared_ptr<HubPage> MakeAppearance()
{
    auto page = std::make_shared<HubPage>(LITE_PAGE_APPEARANCE, L"Appearance");
    page->AddSchema(kSuite);
    // The other materials belong to their apps' pages; this says what they are and leads there.
    struct Link { HubApp const* app; const wchar_t *section, *key, *glyph; };
    for (auto const& l : { Link{ &kStart, L"look", L"material", L"ECA5" }, Link{ &kTaskbar, L"bar", L"material", L"E90E" },
                           Link{ &kScreenshots, L"ui", L"bar_style", L"E722" } }) {
        const auto item = SchemaItem(*l.app, l.section, l.key);
        if (!item || !Installed(*l.app)) continue;
        const std::wstring id = std::wstring(l.app->id) + L"." + l.section + L"." + l.key;
        const int target = l.app->page;
        page->Add(MakeLink(l.glyph, Schema(*l.app).GetNamedString(L"name").c_str(), ChoiceLabel(item, Settings(*l.app).Get(item)),
                           [target, id] { GoTo(target, id); }).root);
    }
    page->AddReset(kSuite, L"Reset appearance", L"Start, taskbar and screenshot settings stay");
    return page;
}

// ---- Background activity

struct Usage {
    double memory = 0;       // MB, what Task Manager shows
    ULONGLONG cpu = 0;       // 100 ns, since the process started
};

// By the name the row shows. The Hub's own processes and Lited's children all run from the install folder.
static std::map<std::wstring, Usage> SampleProcesses()
{
    struct MemoryEx2 : PROCESS_MEMORY_COUNTERS_EX {   // PROCESS_MEMORY_COUNTERS_EX2, newer than this SDK
        SIZE_T privateWorkingSet;
        ULONG64 sharedCommit;
    };
    std::map<std::wstring, Usage> found;
    const std::wstring root = InstallDir() + L"\\";
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return found;
    PROCESSENTRY32W e{ sizeof e };
    for (BOOL more = Process32FirstW(snapshot, &e); more; more = Process32NextW(snapshot, &e)) {
        if (_wcsicmp(e.szExeFile, L"LiteShell.exe")) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID);
        if (!p) continue;
        wchar_t path[MAX_PATH];
        DWORD n = MAX_PATH;
        if (QueryFullProcessImageNameW(p, 0, path, &n) && !_wcsnicmp(path, root.c_str(), root.size())) {
            std::wstring name = path + root.size();
            name = name.substr(0, name.find(L'\\'));
            Usage& u = found[!_wcsicmp(name.c_str(), L"LiteStart") ? L"Start" : !_wcsicmp(name.c_str(), L"LiteSnip") ? L"Screenshots"
                             : !_wcsicmp(name.c_str(), L"LiteBar") ? L"Taskbar" : !_wcsicmp(name.c_str(), L"Hub") ? L"This window" : L"LiteShell"];
            MemoryEx2 m{};
            m.cb = sizeof m;
            if (GetProcessMemoryInfo(p, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m)) u.memory += double(m.privateWorkingSet) / (1024 * 1024);
            FILETIME made, ended, kernel, user;
            if (GetProcessTimes(p, &made, &ended, &kernel, &user))
                u.cpu += (ULONGLONG(kernel.dwHighDateTime) << 32 | kernel.dwLowDateTime) + (ULONGLONG(user.dwHighDateTime) << 32 | user.dwLowDateTime);
        }
        CloseHandle(p);
    }
    CloseHandle(snapshot);
    return found;
}

// Samples every 2 seconds, only while it is open and the window is in front. Owned by the page, as Switch.
struct Activity {
    SettingsExpander view;
    bool front = true;
    std::map<std::wstring, Usage> last;
    ULONGLONG at = 0;   // ms, when `last` was taken; 0 for never
    Microsoft::UI::Dispatching::DispatcherQueueTimer timer{ nullptr };
    std::map<std::wstring, TextBlock> values;

    TextBlock Row(std::wstring const& name, std::wstring const& value)
    {
        TextBlock v = MakeText(value, L"CardText");
        view.rows.Children().Append(MakeCard(L"", name, L"", v, true).root);
        return v;
    }

    void Show(std::map<std::wstring, Usage> const& now)
    {
        if (!timer.IsRunning()) return;   // closed while the sample was taken
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        const ULONGLONG time = GetTickCount64();
        const double span = double(time - at) * 10000 * si.dwNumberOfProcessors;
        const bool same = now.size() == values.size() && std::all_of(now.begin(), now.end(), [this](auto const& n) { return values.count(n.first) != 0; });
        if (!same) {   // a process came or went
            view.rows.Children().Clear();
            values.clear();
            for (auto const& [name, u] : now) values.emplace(name, Row(name, L""));
            if (AppOn(kTaskbar, Status())) Row(L"Taskbar", L"Runs inside Explorer");
        }
        double memory = 0, cpu = 0;
        wchar_t text[64];
        for (auto const& [name, u] : now) {
            const auto before = last.find(name);
            const double percent = at && before != last.end() && u.cpu >= before->second.cpu ? 100. * double(u.cpu - before->second.cpu) / span : 0;
            swprintf_s(text, L"%.1f MB, %.1f%% CPU", u.memory, percent);
            values.at(name).Text(text);
            memory += u.memory;
            cpu += percent;
        }
        swprintf_s(text, L"%.0f MB, %.1f%% CPU in all", memory, cpu);
        view.header.Describe(text);
        last = now;
        at = time;
    }
};

static void AddActivity(HubPage& page)
{
    static const wchar_t kWhat[] = L"What LiteShell uses while you work";
    auto a = std::make_shared<Activity>();
    a->view = MakeExpander(L"E9D9", L"Background activity", kWhat);
    auto sample = [weak = std::weak_ptr(a)] {
        OnWorker([weak] {
            auto now = SampleProcesses();
            OnUi([weak, now] {
                if (auto a = weak.lock()) a->Show(now);
            });
        });
    };
    a->timer = page.root.DispatcherQueue().CreateTimer();
    a->timer.Interval(std::chrono::seconds(2));
    a->timer.Tick([sample](auto&&, auto&&) { sample(); });
    auto run = [weak = std::weak_ptr(a), sample](bool open) {
        const auto a = weak.lock();
        if (!a || (open && a->front) == a->timer.IsRunning()) return;
        if (!open || !a->front) return a->timer.Stop();
        a->at = 0;
        a->timer.Start();
        sample();
    };
    a->view.root.Expanding([run](auto&&, auto&&) { run(true); });
    a->view.root.Collapsed([run, weak = std::weak_ptr(a)](auto&&, auto&&) {
        run(false);
        if (auto a = weak.lock()) a->view.header.Describe(kWhat);
    });
    page.onFront.push_back([a, run](bool front) {
        a->front = front;
        run(a->view.root.IsExpanded());
    });
    page.Mark(L"home.activity", a->view.header, a->view.root);
    a->view.root.Margin({ 0, 20, 0, 0 });
    page.Add(a->view.root);
}

// ---- Home

static std::shared_ptr<HubPage> MakeHome()
{
    auto page = std::make_shared<HubPage>(LITE_PAGE_HOME, L"Home");
    page->ShowProblems();
    page->AddPreview(Scene::Desktop);
    bool hasQuick = false;
    auto quick = [&](HubApp const& app, const wchar_t* section, const wchar_t* key, SettingLook const& look) {
        if (!Installed(app) || !Settings(app).readable) return;
        if (auto item = SchemaItem(app, section, key)) {
            if (!std::exchange(hasQuick, true)) page->Group(L"Quick settings");
            page->AddSetting(app, item, page->body, false, look);
        }
    };
    quick(kStart, L"look", L"layout", { L"choice", L"Start layout", kStart.glyph });
    quick(kTaskbar, L"bar", L"material", { nullptr, L"Taskbar material", kTaskbar.glyph });
    quick(kScreenshots, L"hotkey", L"capture", { nullptr, L"Screenshot shortcut", kScreenshots.glyph });
    AddActivity(*page);
    return page;
}

// ---- first run

std::shared_ptr<HubPage> MakeWelcome(std::function<void()> done)
{
    auto page = std::make_shared<HubPage>(LITE_PAGE_HOME, L"Welcome to LiteShell");
    page->Add(MakeText(L"Choose how your PC looks. You can change all of this later.", L"CardTitle"));
    auto choose = [&](HubApp const& app, const wchar_t* section, const wchar_t* key, std::wstring const& title) {
        if (!Installed(app) || !Settings(app).readable) return;
        const auto item = SchemaItem(app, section, key);
        if (!item) return;
        page->Group(title);
        Setting& s = page->AddSetting(app, item, page->body, false);
        if (s.type == L"tiles") s.card.title.Visibility(Visibility::Collapsed);
    };
    choose(kStart, L"look", L"layout", L"Start");
    choose(kTaskbar, L"bar", L"shape", L"Taskbar");
    choose(kScreenshots, L"hotkey", L"capture", L"Screenshots");
    StackPanel buttons;
    buttons.Orientation(Orientation::Horizontal);
    buttons.Spacing(8);
    buttons.HorizontalAlignment(HorizontalAlignment::Right);
    buttons.Margin({ 0, 24, 0, 0 });
    Button ok = MakeButton(L"Done", done, true), skip = MakeButton(L"Skip", done);
    ok.MinWidth(120);
    skip.MinWidth(120);
    buttons.Children().Append(ok);
    buttons.Children().Append(skip);
    page->Add(buttons);
    return page;
}

std::shared_ptr<HubPage> MakePage(int id)
{
    switch (id) {
    case LITE_PAGE_APPEARANCE: return MakeAppearance();
    case LITE_PAGE_START: return MakeAppPage(kStart);
    case LITE_PAGE_TASKBAR: return MakeAppPage(kTaskbar);
    case LITE_PAGE_SCREENSHOTS: return MakeAppPage(kScreenshots);
    case LITE_PAGE_SYSTEM: return MakeSystemPage();
    default: return MakeHome();
    }
}
