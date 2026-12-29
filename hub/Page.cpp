#include "pch.h"
#include "Page.h"

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
namespace json = Windows::Data::Json;
using Windows::Foundation::IInspectable;

HubPage::HubPage(int id, std::wstring const& title) : id(id)
{
    for (int i = 0; i < 3; ++i) {
        RowDefinition r;
        r.Height(i < 2 ? GridLengthHelper::Auto() : GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
        root.RowDefinitions().Append(r);
    }
    TextBlock heading = MakeText(title, L"PageTitle");
    heading.MaxWidth(1000);
    m_message = InfoBar();
    m_message.MaxWidth(1000);
    m_message.Closed([](InfoBar const& bar, InfoBarClosedEventArgs const&) { bar.Visibility(Visibility::Collapsed); });
    m_message.Visibility(Visibility::Collapsed);
    body.Spacing(4);
    body.MaxWidth(1000);
    m_problems = StackPanel();
    m_problems.Spacing(4);
    Add(m_problems);
    Grid center;   // ScrollViewer itself puts content with a MaxWidth in the wrong place
    center.Children().Append(body);
    scroll.Content(center);
    Grid::SetRow(m_message, 1);
    Grid::SetRow(scroll, 2);
    root.Children().Append(heading);
    root.Children().Append(m_message);
    root.Children().Append(scroll);
    heading.Margin({ 26, 12, 26, 16 });
    m_message.Margin({ 26, 0, 26, 12 });
    body.Margin({ 26, 0, 26, 32 });
}

void HubPage::Group(std::wstring const& title)
{
    TextBlock t = MakeText(title, L"GroupTitle");
    if (body.Children().Size() == 1) t.Margin({ 1, 0, 0, 4 });   // only the empty problem list is above it
    Add(t);
}

void HubPage::Say(InfoBarSeverity severity, std::wstring const& text)
{
    m_message.Severity(severity);
    m_message.Message(text);
    m_message.Visibility(Visibility::Visible);
    m_message.IsOpen(true);
}

// ---- problems

struct Problem {
    int page;
    InfoBarSeverity severity;
    std::wstring title, text, button;
    std::function<void()> fix;
};

// LiteSnip's error codes (LiteSnipError) in the user's words.
static std::wstring ErrorText(unsigned code)
{
    switch (code) {
    case LITESNIP_ERR_HOTKEY_TAKEN: return L"Windows or another app uses this shortcut. Turn on override or choose another shortcut.";
    case LITESNIP_ERR_HOOK_FAILED: return L"The shortcut could not be overridden. Restart LiteShell or choose another shortcut.";
    case LITESNIP_ERR_SETTINGS_UNREADABLE: return L"The settings file cannot be read, so the defaults are used.";
    case LITESNIP_ERR_SETTINGS_INVALID: return L"Some values in the settings file are not valid, so their defaults are used.";
    case LITESNIP_ERR_SETTINGS_NEWER: return L"The settings come from a newer version of LiteShell. Update LiteShell to use them.";
    case LITESNIP_ERR_SETTINGS_WRITE: return L"The settings file cannot be written.";
    case LITESNIP_ERR_SPAWN_FAILED: return L"The screenshot tool cannot start. Install LiteShell again.";
    case LITESNIP_ERR_CAPTURE_CRASHED: return L"The last screenshot was lost because the screenshot tool closed unexpectedly.";
    default: return L"The shortcut could not be turned on. Turn screenshots off and on again.";
    }
}

static void StartSuite()
{
    OnWorker([] {
        const bool ok = StartLited();
        OnUi([ok] {
            if (!ok) Log(L"LiteShell.exe could not be started from " + InstallDir());
            RefreshStatus();
        });
    });
}

static std::vector<Problem> FindProblems()
{
    std::vector<Problem> found;
    const SuiteStatus& s = Status();
    const bool start = AppOn(kStart, s), bar = AppOn(kTaskbar, s), shots = AppOn(kScreenshots, s);
    if (!s.lited) {
        if (start || bar || shots)
            found.push_back({ LITE_PAGE_HOME, InfoBarSeverity::Warning, L"LiteShell is not running",
                              L"Start, the screenshot shortcut and the taskbar's look need it.", L"Start LiteShell", StartSuite });
        return found;
    }
    if (StartGaveUp())
        found.push_back({ LITE_PAGE_START, InfoBarSeverity::Warning, L"Start is not running", L"It closed unexpectedly.", L"Start it again",
                          [] { OnWorker([] { Lited(LITED_CMD_START_ON); }); } });
    if (bar && s.bar == LITEBAR_STATE_NEEDS_RESTART)
        found.push_back({ LITE_PAGE_TASKBAR, InfoBarSeverity::Informational, L"Restart Explorer to finish",
                          L"The taskbar still uses the version from before the update.", L"Restart Explorer", [] { RestartExplorer(); } });
    if (bar && s.bar == LITEBAR_STATE_PARTIAL)
        found.push_back({ LITE_PAGE_TASKBAR, InfoBarSeverity::Informational, L"Part of the taskbar's look is missing",
                          L"This version of Windows does not support all of it.", L"", {} });
    const unsigned error = LITESNIP_STATUS_ERROR(s.lited);
    if (shots && !(s.lited & LITESNIP_STATUS_HOTKEY_ACTIVE))
        found.push_back({ LITE_PAGE_SCREENSHOTS, InfoBarSeverity::Warning, L"The screenshot shortcut does not work", ErrorText(error),
                          L"Change the shortcut", [] { GoTo(LITE_PAGE_SCREENSHOTS, L"litesnip.hotkey.capture"); } });
    else if (shots && error)
        found.push_back({ LITE_PAGE_SCREENSHOTS, InfoBarSeverity::Warning, L"Screenshots need attention", ErrorText(error), L"", {} });
    return found;
}

// Home shows them all, another page its own.
void HubPage::ShowProblems()
{
    auto update = [this] {
        std::vector<Problem> show;
        std::wstring key;
        for (auto& p : FindProblems()) {
            if (id != LITE_PAGE_HOME && p.page != id && p.page != LITE_PAGE_HOME) continue;
            key += p.title + p.text;
            show.push_back(std::move(p));
        }
        if (key == m_shownProblems) return;   // a bar that is still true stays, with its focus
        m_shownProblems = key;
        m_problems.Children().Clear();
        for (auto const& p : show) {
            InfoBar bar;
            bar.IsClosable(false);
            bar.IsOpen(true);
            bar.Severity(p.severity);
            bar.Title(p.title);
            bar.Message(p.text);
            if (p.fix) bar.ActionButton(MakeButton(p.button, p.fix));
            m_problems.Children().Append(bar);
        }
        m_problems.Margin({ 0, 0, 0, show.empty() ? 0. : 12. });
    };
    update();
    onStatus.push_back(update);
}

// ---- the picture

PreviewState CurrentPreview()
{
    PreviewState p;
    LiteLookLoad(LITE_MODE_SYSTEM, &p.system);
    p.app = Look();
    const Settings start(kStart), bar(kTaskbar), snip(kScreenshots);
    auto value = [](Settings const& s, HubApp const& app, const wchar_t* section, const wchar_t* key) { return s.Get(SchemaItem(app, section, key)); };
    p.startLayout = value(start, kStart, L"look", L"layout");
    p.startStyle = value(start, kStart, L"look", L"style");
    p.startMaterial = value(start, kStart, L"look", L"material");
    p.startCompact = value(start, kStart, L"look", L"compact") == L"true";
    p.barShape = value(bar, kTaskbar, L"bar", L"shape");
    p.barMaterial = value(bar, kTaskbar, L"bar", L"material");
    p.barTint = value(bar, kTaskbar, L"bar", L"tint");
    p.barTintStrength = _wtoi(value(bar, kTaskbar, L"bar", L"tint_strength").c_str());
    p.barIndicator = value(bar, kTaskbar, L"apps", L"indicator");
    p.clockTimeOnly = value(bar, kTaskbar, L"clock", L"time_only") == L"true";
    p.clockSemibold = value(bar, kTaskbar, L"clock", L"semibold") == L"true";
    p.snipStyle = value(snip, kScreenshots, L"ui", L"style");
    p.snipMaterial = value(snip, kScreenshots, L"ui", L"bar_style");
    p.startOn = AppOn(kStart, Status());
    p.barOn = AppOn(kTaskbar, Status());
    p.snipOn = AppOn(kScreenshots, Status());
    p.startInstalled = Installed(kStart);
    p.barInstalled = Installed(kTaskbar);
    p.snipInstalled = Installed(kScreenshots);
    return p;
}

void HubPage::AddPreview(Scene scene)
{
    m_preview = MakePreview(scene, CurrentPreview(), [](Scene part) {
        GoTo(part == Scene::Start ? LITE_PAGE_START : part == Scene::Taskbar ? LITE_PAGE_TASKBAR : LITE_PAGE_SCREENSHOTS);
    });
    m_preview.root.Margin({ 0, 0, 0, 8 });
    Add(m_preview.root);
    auto update = [this] { if (m_preview.update) m_preview.update(CurrentPreview()); };
    onStatus.push_back(update);
    onLook.push_back(update);
    onSetting.push_back(update);
}

// ---- finding a card

void HubPage::Mark(std::wstring const& setting, Card const& card, Expander const& inside)
{
    m_places[setting] = { card, inside, {} };
}

void HubPage::Show(std::wstring const& setting)
{
    const auto it = m_places.find(setting);
    if (it == m_places.end()) return;
    if (it->second.inside) it->second.inside.IsExpanded(true);
    // The new page, or the expander, has no size yet.
    root.DispatcherQueue().TryEnqueue(Microsoft::UI::Dispatching::DispatcherQueuePriority::Low, Live([this, setting] {
        const Card card = m_places[setting].card;
        if (!card.root) return;
        BringIntoViewOptions o;
        o.AnimationDesired(Look().animations);
        o.VerticalAlignmentRatio(.3);
        card.root.StartBringIntoView(o);
        if (auto e = Input::FocusManager::FindFirstFocusableElement(card.root).try_as<Control>()) e.Focus(FocusState::Programmatic);
        Flash(card, Look().animations);
    }));
}
