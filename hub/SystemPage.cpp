// System: updates, start at sign-in, files, about.
#include "pch.h"
#include "Page.h"
#include "../installer/version.h"

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using Microsoft::UI::Xaml::Automation::AutomationProperties;
using Windows::Foundation::IInspectable;

static const wchar_t kRepo[] = L"https://github.com/neonekki/LiteShell";
static const wchar_t kRun[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t kApproved[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";

static void Open(std::wstring const& what)
{
    ShellExecuteW(nullptr, L"open", what.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// ---- release notes

// GitHub's release text, as far as our own releases use Markdown: headings, bullets, bold, code and links.
static void ShowNotes(StackPanel const& into, std::wstring const& notes)
{
    for (size_t at = 0; at < notes.size();) {
        const size_t end = std::min(notes.find(L'\n', at), notes.size());
        std::wstring line = notes.substr(at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
        const bool heading = line.starts_with(L"#");
        if (heading) line.erase(0, line.find_first_not_of(L"# "));
        if (line.starts_with(L"- ") || line.starts_with(L"* ")) line.replace(0, 1, L"\u2022 ");
        for (auto mark : { L"**", L"`" })
            for (size_t m; (m = line.find(mark)) != std::wstring::npos;) line.erase(m, wcslen(mark));
        for (size_t open; (open = line.find(L"](")) != std::wstring::npos;) {   // [text](address) keeps its text
            const size_t from = line.rfind(L'[', open), to = line.find(L')', open);
            if (from == std::wstring::npos || to == std::wstring::npos) break;
            line.erase(open, to - open + 1);
            line.erase(from, 1);
        }
        if (line.empty()) continue;
        TextBlock t = MakeText(line, heading ? L"BodyStrongTextBlockStyle" : L"BodyTextBlockStyle");
        t.IsTextSelectionEnabled(true);
        if (heading && into.Children().Size()) t.Margin({ 0, 8, 0, 0 });
        into.Children().Append(t);
    }
}

// ---- updates

// Owned by the page, as Switch in Pages.cpp.
struct UpdateCard {
    Card card;
    Button check;
    ProgressBar bar;
    SettingsExpander found;
    Button install{ nullptr };

    void Show()
    {
        const UpdateState& u = Updates();
        const bool ready = u.step == UpdateState::Available || u.step == UpdateState::Installing || (u.step == UpdateState::Failed && !u.update.version.empty());
        card.Describe(u.step == UpdateState::Checking ? L"Checking for updates"
                      : u.step == UpdateState::UpToDate ? L"You have the newest version"
                      : u.step == UpdateState::Failed ? u.error
                      : ready ? L"LiteShell " + u.update.version + L" is available"
                              : L"Updates are looked up when this window opens");
        check.IsEnabled(u.step != UpdateState::Checking);
        check.Visibility(ready && u.step != UpdateState::Failed ? Visibility::Collapsed : Visibility::Visible);
        install.Visibility(ready ? Visibility::Visible : Visibility::Collapsed);
        found.root.Visibility(ready ? Visibility::Visible : Visibility::Collapsed);
        install.IsEnabled(u.step != UpdateState::Installing);
        install.Content(box_value(u.step == UpdateState::Installing ? L"Installing" : L"Install"));
        bar.Visibility(u.step == UpdateState::Installing ? Visibility::Visible : Visibility::Collapsed);
        bar.IsIndeterminate(u.progress <= 0 || u.progress >= 1);
        bar.Value(u.progress);
        if (!ready || found.rows.Children().Size()) return;
        wchar_t size[32] = L"";
        if (u.update.size) swprintf_s(size, L"%.0f MB", double(u.update.size) / (1024 * 1024));
        found.header.title.Text(L"What is new in " + u.update.version);
        found.header.Describe(size);
        StackPanel notes;
        notes.Spacing(4);
        notes.Padding({ 58, 12, 44, 16 });
        ShowNotes(notes, u.update.notes);
        found.rows.Children().Append(notes);
    }
};

static void AddUpdates(HubPage& page)
{
    auto u = std::make_shared<UpdateCard>();
    u->check = MakeButton(L"Check for updates", [] { CheckForUpdate(true); });
    u->install = MakeButton(L"Install", [] { RunUpdate(); }, true);
    StackPanel buttons;
    buttons.Orientation(Orientation::Horizontal);
    buttons.Spacing(8);
    buttons.Children().Append(u->check);
    buttons.Children().Append(u->install);
    u->card = MakeCard(L"E895", L"LiteShell " LITESHELL_VERSION_STR, L"", buttons);
    u->bar.Maximum(1);
    AutomationProperties::SetName(u->bar, L"Update progress");
    u->found = MakeExpander(L"E789", L"What is new", L"");
    page.Mark(L"system.update", u->card);
    page.Add(u->card.root);
    page.Add(u->bar);
    page.Add(u->found.root);
    u->Show();
    page.onUpdate.push_back([u] { u->Show(); });
}

// ---- start at sign-in

// Windows keeps "off" beside the Run value, as Task Manager and Settings do; Lited keeps writing the value itself.
static bool StartupAllowed(HKEY root)
{
    BYTE v[12];
    DWORD size = sizeof v;
    return RegGetValueW(root, kApproved, L"LiteShell", RRF_RT_REG_BINARY, nullptr, v, &size) != ERROR_SUCCESS || !(v[0] & 1);
}

static bool AllowStartup(bool on)
{
    struct { DWORD state; FILETIME since; } v{ on ? 2u : 3u, {} };
    if (!on) GetSystemTimeAsFileTime(&v.since);
    return RegSetKeyValueW(HKEY_CURRENT_USER, kApproved, L"LiteShell", REG_BINARY, &v, sizeof v) == ERROR_SUCCESS;
}

static void AddStartup(HubPage& page)
{
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kRun, L"LiteShell", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
        // Set by setup for every user, so only Windows' own page can change it.
        const Card card = MakeLink(L"E7E8", L"Start at sign-in", StartupAllowed(HKEY_LOCAL_MACHINE) ? L"On for everyone on this PC" : L"Off",
                                   [] { Open(L"ms-settings:startupapps"); }, true);
        page.Mark(L"system.startup", card);
        return page.Add(card.root);
    }
    ToggleSwitch toggle;
    toggle.IsOn(StartupAllowed(HKEY_CURRENT_USER));
    AutomationProperties::SetName(toggle, L"Start at sign-in");
    toggle.Toggled(page.Live([&page](IInspectable const& s, RoutedEventArgs const&) {
        const auto t = s.as<ToggleSwitch>();
        if (t.IsOn() == StartupAllowed(HKEY_CURRENT_USER) || AllowStartup(t.IsOn())) return;
        page.Say(InfoBarSeverity::Error, L"This could not be saved.");
        t.IsOn(!t.IsOn());
    }));
    const Card card = MakeCard(L"E7E8", L"Start at sign-in", L"", WithState(toggle));
    page.Mark(L"system.startup", card);
    page.Add(card.root);
}

// ---- the page

std::shared_ptr<HubPage> MakeSystemPage()
{
    auto page = std::make_shared<HubPage>(LITE_PAGE_SYSTEM, L"System");
    AddUpdates(*page);
    AddStartup(*page);

    page->Group(L"Files");
    auto exists = [](std::wstring const& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; };
    auto files = [&](std::wstring const& id, std::wstring const& glyph, std::wstring const& title, std::vector<std::pair<std::wstring, std::wstring>> const& list) {
        const auto e = MakeExpander(glyph, title, L"");
        for (auto const& [name, path] : list) {
            if (!exists(path)) continue;
            Button open = MakeButton(L"Open", [path] { Open(path); });
            AutomationProperties::SetName(open, L"Open " + name);
            e.rows.Children().Append(MakeCard(L"", name, path, open, true).root);
        }
        if (!e.rows.Children().Size()) e.rows.Children().Append(MakeCard(L"", L"Nothing here yet", L"", nullptr, true).root);
        page->Mark(id, e.header, e.root);
        page->Add(e.root);
    };
    files(L"system.folders", L"E8B7", L"Settings folders",
          { { L"Appearance and this window", ExpandPath(L"%APPDATA%\\LiteShell") }, { L"Start", ExpandPath(L"%APPDATA%\\LiteStart") },
            { L"Taskbar", ExpandPath(L"%APPDATA%\\LiteBar") }, { L"Screenshots", ExpandPath(L"%APPDATA%\\LiteSnip") } });
    files(L"system.logs", L"E9F9", L"Logs",
          { { L"This window", LogFile() }, { L"Start", ExpandPath(L"%LOCALAPPDATA%\\LiteStart\\litestart.log") },
            { L"Taskbar", ExpandPath(L"%TEMP%\\TaskbarLite.log") }, { L"Screenshots", ExpandPath(L"%APPDATA%\\LiteSnip\\litesnip.log") } });

    page->Group(L"About");
    const auto about = MakeExpander(L"E946", L"About LiteShell", L"Made by neonekki");
    auto link = [&](std::wstring const& title, std::wstring const& text, std::wstring const& label, std::wstring const& address) {
        HyperlinkButton b;
        b.Content(box_value(label));
        b.Click([address](IInspectable const&, RoutedEventArgs const&) { Open(address); });
        AutomationProperties::SetName(b, title + L", " + label);
        about.rows.Children().Append(MakeCard(L"", title, text, b, true).root);
    };
    link(L"License", L"PolyForm Noncommercial 1.0.0. Free for any use that is not commercial.", L"Read it", std::wstring(kRepo) + L"/blob/main/LICENSE");
    link(L"Credits", L"Start began as a fork of Open-Shell, the continuation of Classic Shell by Ivo Beltchev.", L"All notices",
         std::wstring(kRepo) + L"/blob/main/THIRD_PARTY_NOTICES.md");
    link(L"Source code", L"", L"GitHub", kRepo);
    page->Mark(L"system.about", about.header, about.root);
    page->Add(about.root);
    const Card uninstall = MakeLink(L"E74D", L"Uninstall LiteShell", L"In Windows Settings, under Installed apps", [] { Open(L"ms-settings:appsfeatures"); }, true);
    page->Mark(L"system.uninstall", uninstall);
    page->Add(uninstall.root);
    return page;
}
