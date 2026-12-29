#include "pch.h"
#include "Search.h"
#include "Suite.h"
#include "Cards.h"

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using Windows::Foundation::IInspectable;

static std::wstring Lower(std::wstring s)
{
    CharLowerBuffW(s.data(), DWORD(s.size()));
    return s;
}

static std::vector<Hit> const& Index()
{
    static const std::vector<Hit> hits = [] {
        std::vector<Hit> all;
        for (auto const* app : { &kSuite, &kStart, &kTaskbar, &kScreenshots }) {
            if (app != &kSuite && !Installed(*app)) continue;
            const auto schema = Schema(*app);
            const std::wstring page = schema.GetNamedString(L"name").c_str();
            for (auto const& g : schema.GetNamedArray(L"groups")) {
                const std::wstring group = g.GetObject().GetNamedString(L"title").c_str();
                for (auto const& i : g.GetObject().GetNamedArray(L"items")) {
                    const auto item = i.GetObject();
                    const std::wstring label = item.GetNamedString(L"label").c_str();
                    std::wstring words = item.GetNamedString(L"description", L"").c_str();
                    if (auto choices = item.GetNamedArray(L"choices", nullptr))
                        for (auto const& c : choices) words += std::wstring(L" ") + c.GetArray().GetStringAt(1).c_str();
                    all.push_back({ label, group == label ? page : page + L", " + group, words, app->page,
                                    std::wstring(app->id) + L"." + item.GetNamedString(L"section").c_str() + L"." + item.GetNamedString(L"key").c_str() });
                }
            }
        }
        const Hit own[] = {
            { L"Turn Start on or off", L"Start", L"enable disable menu", LITE_PAGE_START, L"litestart.general.enabled" },
            { L"Most used apps", L"Start", L"clear forget reset", LITE_PAGE_START, L"litestart.used" },
            { L"Reset Start settings", L"Start", L"default", LITE_PAGE_START, L"litestart.reset" },
            { L"Turn the taskbar look on or off", L"Taskbar", L"enable disable", LITE_PAGE_TASKBAR, L"litebar.general.enabled" },
            { L"Restart Explorer", L"Taskbar, Troubleshooting", L"fix repair", LITE_PAGE_TASKBAR, L"litebar.restart" },
            { L"Reset taskbar settings", L"Taskbar", L"default", LITE_PAGE_TASKBAR, L"litebar.reset" },
            { L"Turn screenshots on or off", L"Screenshots", L"enable disable", LITE_PAGE_SCREENSHOTS, L"litesnip.general.enabled" },
            { L"Take a screenshot now", L"Screenshots", L"capture", LITE_PAGE_SCREENSHOTS, L"litesnip.take" },
            { L"Saved screenshots", L"Screenshots", L"open folder pictures", LITE_PAGE_SCREENSHOTS, L"litesnip.open" },
            { L"Reset screenshot settings", L"Screenshots", L"default", LITE_PAGE_SCREENSHOTS, L"litesnip.reset" },
            { L"Reset appearance", L"Appearance", L"default", LITE_PAGE_APPEARANCE, L"liteshell.reset" },
            { L"Background activity", L"Home", L"memory cpu ram processes usage", LITE_PAGE_HOME, L"home.activity" },
            { L"Check for updates", L"System", L"version new release install", LITE_PAGE_SYSTEM, L"system.update" },
            { L"Start at sign-in", L"System", L"autostart startup boot login", LITE_PAGE_SYSTEM, L"system.startup" },
            { L"Settings folders", L"System, Files", L"ini appdata", LITE_PAGE_SYSTEM, L"system.folders" },
            { L"Logs", L"System, Files", L"error diagnose", LITE_PAGE_SYSTEM, L"system.logs" },
            { L"About LiteShell", L"System", L"license credits source code version", LITE_PAGE_SYSTEM, L"system.about" },
            { L"Uninstall LiteShell", L"System", L"remove", LITE_PAGE_SYSTEM, L"system.uninstall" },
        };
        for (auto const& h : own) {
            if (HubApp const* app = AppByPage(h.page); app && !Installed(*app)) continue;
            all.push_back(h);
        }
        return all;
    }();
    return hits;
}

// 0 for no match. Every word of the query has to be somewhere; the label counts most.
static int Score(Hit const& h, std::wstring const& query)
{
    const std::wstring label = L" " + Lower(h.label), all = label + L" " + Lower(h.place) + L" " + Lower(h.words);
    int score = label.starts_with(L" " + query) ? 100 : 0;
    for (size_t at = 0; at < query.size();) {
        const size_t end = std::min(query.find(L' ', at), query.size());
        const std::wstring word = query.substr(at, end - at);
        at = end + 1;
        if (word.empty()) continue;
        score += label.find(L" " + word) != std::wstring::npos ? 20 : label.find(word) != std::wstring::npos ? 10
                 : all.find(L" " + word) != std::wstring::npos ? 5 : all.find(word) != std::wstring::npos ? 2 : -1000;
    }
    return std::max(score, 0);
}

Windows::Foundation::Collections::IVector<IInspectable> SearchResults(std::wstring const& text)
{
    auto results = single_threaded_vector<IInspectable>();
    std::wstring query = Lower(text);
    query.erase(0, std::min(query.find_first_not_of(L' '), query.size()));
    if (query.empty()) return results;
    std::vector<std::pair<int, size_t>> found;
    for (size_t i = 0; i < Index().size(); ++i)
        if (const int s = Score(Index()[i], query)) found.emplace_back(-s, i);
    std::sort(found.begin(), found.end());
    if (found.size() > 8) found.resize(8);
    auto line = [&](std::wstring const& label, std::wstring const& place, int index) {
        StackPanel p;
        p.Padding({ 0, 6, 0, 8 });
        p.Children().Append(MakeText(label, L"CardTitle"));
        if (!place.empty()) p.Children().Append(MakeText(place, L"CardText"));
        p.Tag(box_value(index));
        Automation::AutomationProperties::SetName(p, place.empty() ? label : label + L", " + place);
        results.Append(p);
    };
    for (auto const& [score, i] : found) line(Index()[i].label, Index()[i].place, int(i));
    if (found.empty()) line(L"No results", L"", -1);
    return results;
}

Hit const* SearchHit(IInspectable const& chosen)
{
    const auto e = chosen.try_as<FrameworkElement>();
    const int i = e ? unbox_value_or<int>(e.Tag(), -1) : -1;
    return i < 0 ? nullptr : &Index()[size_t(i)];
}
