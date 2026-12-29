// A page of the Hub, and what it may ask of the window. A page lives while it shows; leaving it destroys it.
#pragma once
#include "Suite.h"
#include "Look.h"
#include "Cards.h"
#include "Preview.h"
#include "Updater.h"

// ---- the window (MainWindow.xaml.cpp)

struct UpdateState {
    enum { Unknown, Checking, UpToDate, Available, Installing, Failed } step = Unknown;
    Update update;
    double progress = 0;
    std::wstring error;
};

void GoTo(int page, std::wstring const& setting = L"");   // setting: "litebar.bar.material", a card to jump to
SuiteStatus const& Status();
bool StartGaveUp();               // LiteStart is on but has not been running for a while
void RefreshStatus();
UpdateState const& Updates();
winrt::fire_and_forget CheckForUpdate(bool manual = false);
winrt::fire_and_forget RunUpdate();
winrt::fire_and_forget RestartExplorer();   // asks first
bool RestartingExplorer();
// A question with one button besides Cancel. False when it was not answered with it.
winrt::Windows::Foundation::IAsyncOperation<bool> Ask(std::wstring title, std::wstring text, std::wstring button);
HWND HubWindow();

// ---- one setting, made from its schema line (Setting.cpp)

struct HubPage;

struct Setting {
    HubApp const* app = nullptr;
    winrt::Windows::Data::Json::JsonObject spec{ nullptr };
    std::wstring section, key, type, label, description;
    std::wstring value;                                // as the control shows it
    Card card;
    winrt::Microsoft::UI::Xaml::Controls::ContentControl host{ nullptr };   // holds the control, so it can be disabled as one
    std::function<void(std::wstring const&)> show;     // puts a value into the control
    std::function<void()> repaint;                     // draws the pictures again
    bool quiet = false;                                // the control is being set by code

    std::wstring Id() const { return std::wstring(app->id) + L"." + section + L"." + key; }
};

// Differences from the schema line, for a setting shown on another page.
struct SettingLook {
    const wchar_t* type = nullptr;
    const wchar_t* label = nullptr;
    const wchar_t* glyph = nullptr;
};

// Empty when the text can be saved, else what is wrong with it.
std::wstring TextProblem(winrt::Windows::Data::Json::JsonObject const& item, std::wstring const& text);
bool IsColor(std::wstring const& v);
std::wstring ChoiceLabel(winrt::Windows::Data::Json::JsonObject const& item, std::wstring const& value);

// ---- the page (Page.cpp)

struct HubPage : std::enable_shared_from_this<HubPage> {
    HubPage(int id, std::wstring const& title);

    int id;
    winrt::Microsoft::UI::Xaml::Controls::Grid root;
    winrt::Microsoft::UI::Xaml::Controls::ScrollViewer scroll;
    winrt::Microsoft::UI::Xaml::Controls::StackPanel body;

    // Called while the page shows.
    std::vector<std::function<void()>> onStatus, onLook, onUpdate, onSetting;
    std::vector<std::function<void(bool)>> onFront;   // the window came to the front, or left it

    // Wraps an event handler, so it does nothing once the page is gone.
    template <typename F> auto Live(F f)
    {
        return [weak = weak_from_this(), f = std::move(f)](auto&&... a) {
            if (auto page = weak.lock()) f(a...);
        };
    }

    void Group(std::wstring const& title);
    void Add(winrt::Microsoft::UI::Xaml::UIElement const& e) { body.Children().Append(e); }
    void Say(winrt::Microsoft::UI::Xaml::Controls::InfoBarSeverity severity, std::wstring const& text);   // above the content
    void ShowProblems();                          // what is wrong now, each with the button that fixes it
    void AddPreview(Scene scene);
    void AddSchema(HubApp const& app);
    Setting& AddSetting(HubApp const& app, winrt::Windows::Data::Json::JsonObject const& spec,
                        winrt::Microsoft::UI::Xaml::Controls::Panel const& into, bool row, SettingLook const& look = {});
    void AddReset(HubApp const& app, std::wstring const& label, std::wstring const& description);
    void Mark(std::wstring const& setting, Card const& card, winrt::Microsoft::UI::Xaml::Controls::Expander const& inside = nullptr);
    void Show(std::wstring const& setting);       // scrolls there and lights it up
    void Change(Setting& s, std::wstring const& value);   // from a control: saves, and updates what depends on it

private:
    void MakeControl(Setting& s);
    void ApplyConditions();
    winrt::fire_and_forget ResetAll(HubApp const& app);

    struct Place {
        Card card;
        winrt::Microsoft::UI::Xaml::Controls::Expander inside{ nullptr };
        std::function<void()> fill;   // makes the expander's rows, when that has not happened yet
    };
    std::map<std::wstring, Place> m_places;
    std::vector<std::unique_ptr<Setting>> m_settings;
    winrt::Microsoft::UI::Xaml::Controls::InfoBar m_message{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel m_problems{ nullptr };
    std::wstring m_shownProblems;
    Preview m_preview;
    bool m_batching = false;
};

PreviewState CurrentPreview();

// Pages.cpp and SystemPage.cpp
std::shared_ptr<HubPage> MakePage(int id);           // LiteHubPage
std::shared_ptr<HubPage> MakeWelcome(std::function<void()> done);
std::shared_ptr<HubPage> MakeSystemPage();
