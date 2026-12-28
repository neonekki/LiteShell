// The two building blocks WinUI lacks, made once with Windows Settings' sizes: a settings card and a settings expander.
#pragma once

struct Card {
    winrt::Microsoft::UI::Xaml::FrameworkElement root{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Grid grid{ nullptr };   // inside root: glyph, texts, control
    winrt::Microsoft::UI::Xaml::Controls::FontIcon glyph{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock title{ nullptr }, description{ nullptr };

    void Describe(std::wstring const& text) const;
    void Dim(bool dim) const;   // as a disabled control
    void Below() const;         // the control always sits below the text, over the whole width
};

struct SettingsExpander {
    Card header;
    winrt::Microsoft::UI::Xaml::Controls::Expander root{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::StackPanel rows{ nullptr };
};

winrt::Microsoft::UI::Xaml::Style Named(const wchar_t* style);   // from Resources/Styles.xaml or WinUI
winrt::Microsoft::UI::Xaml::Controls::TextBlock MakeText(std::wstring const& text, const wchar_t* style = L"BodyTextBlockStyle");

// row: a line inside an expander. The control moves below the text when the card is narrow.
Card MakeCard(std::wstring const& glyph, std::wstring const& title, std::wstring const& description,
              winrt::Microsoft::UI::Xaml::UIElement const& control = nullptr, bool row = false);
// The whole card is a button. leaves: it opens something outside the Hub.
Card MakeLink(std::wstring const& glyph, std::wstring const& title, std::wstring const& description, std::function<void()> click,
              bool leaves = false);
SettingsExpander MakeExpander(std::wstring const& glyph, std::wstring const& title, std::wstring const& description);

winrt::Microsoft::UI::Xaml::Controls::Button MakeButton(std::wstring const& label, std::function<void()> click, bool accent = false);
// On or Off to the left of the switch, as in Windows Settings.
winrt::Microsoft::UI::Xaml::FrameworkElement WithState(winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch const& toggle);
void ShowKeycaps(winrt::Microsoft::UI::Xaml::Controls::StackPanel const& into, std::wstring const& hotkey);   // "Win+Shift+S"
void Flash(Card const& card, bool animate);   // draws the eye to a card for a moment
