#include "pch.h"
#include "Cards.h"

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media::Animation;
using Microsoft::UI::Xaml::Automation::AutomationProperties;
using Windows::Foundation::IInspectable;

static constexpr double kRoomForText = 260;   // less than this beside the control, and the control moves below

Style Named(const wchar_t* style)
{
    return Application::Current().Resources().Lookup(box_value(style)).as<Style>();
}

TextBlock MakeText(std::wstring const& text, const wchar_t* style)
{
    TextBlock t;
    t.Style(Named(style));
    t.Text(text);
    return t;
}

static std::wstring Glyph(std::wstring const& hex)
{
    return std::wstring(1, wchar_t(wcstoul(hex.c_str(), nullptr, 16)));
}

static FontIcon MakeGlyph(std::wstring const& hex, const wchar_t* style)
{
    FontIcon icon;
    icon.Style(Named(style));
    icon.Glyph(Glyph(hex));
    return icon;
}

static ColumnDefinition Column(GridLength width)
{
    ColumnDefinition c;
    c.Width(width);
    return c;
}

void Card::Describe(std::wstring const& text) const
{
    description.Text(text);
    description.Visibility(text.empty() ? Visibility::Collapsed : Visibility::Visible);
}

void Card::Dim(bool dim) const
{
    title.Style(Named(dim ? L"CardTitleDisabled" : L"CardTitle"));
    description.Style(Named(dim ? L"CardTextDisabled" : L"CardText"));
    if (glyph) glyph.Style(Named(dim ? L"CardGlyphDisabled" : L"CardGlyph"));
}

static void Arrange(Grid const& grid, double width)
{
    const auto control = grid.Children().GetAt(grid.Children().Size() - 1).as<FrameworkElement>();
    if (Grid::GetColumnSpan(control) > 1) return;   // always below
    const auto pad = grid.Padding(), margin = control.Margin();
    // Without its margin, which depends on the answer: a width that says "below" and then "beside" again never settles,
    // and XAML stops all layout.
    const double own = control.DesiredSize().Width - margin.Left - margin.Right;
    const bool below = width - pad.Left - pad.Right - own < kRoomForText;
    if (below == (Grid::GetRow(control) == 1)) return;
    Grid::SetRow(control, below ? 1 : 0);
    Grid::SetColumn(control, below ? 1 : 2);
    control.HorizontalAlignment(below ? HorizontalAlignment::Left : HorizontalAlignment::Right);
    control.Margin(below ? Thickness{ 0, 8, 0, 4 } : Thickness{ 24, 0, 0, 0 });
}

void Card::Below() const
{
    const auto control = grid.Children().GetAt(grid.Children().Size() - 1).as<FrameworkElement>();
    Grid::SetRow(control, 1);
    Grid::SetColumn(control, 0);
    Grid::SetColumnSpan(control, 3);
    control.HorizontalAlignment(HorizontalAlignment::Stretch);
    control.Margin({ 0, 0, 0, 0 });
    title.Margin({ 0, 0, 0, 8 });
}

static Card MakeInside(std::wstring const& glyph, std::wstring const& title, std::wstring const& description, UIElement const& control)
{
    Card card;
    card.grid = Grid();
    card.grid.ColumnDefinitions().Append(Column(GridLengthHelper::Auto()));
    card.grid.ColumnDefinitions().Append(Column(GridLengthHelper::FromValueAndType(1, GridUnitType::Star)));
    card.grid.ColumnDefinitions().Append(Column(GridLengthHelper::Auto()));
    for (int i = 0; i < 2; ++i) {
        RowDefinition r;
        r.Height(i ? GridLengthHelper::Auto() : GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
        card.grid.RowDefinitions().Append(r);
    }
    if (!glyph.empty()) {
        card.glyph = MakeGlyph(glyph, L"CardGlyph");
        card.grid.Children().Append(card.glyph);
    }
    StackPanel texts;
    texts.VerticalAlignment(VerticalAlignment::Center);
    card.title = MakeText(title, L"CardTitle");
    card.description = MakeText(L"", L"CardText");
    card.Describe(description);
    texts.Children().Append(card.title);
    texts.Children().Append(card.description);
    Grid::SetColumn(texts, 1);
    card.grid.Children().Append(texts);
    if (control) {
        const auto e = control.as<FrameworkElement>();
        e.VerticalAlignment(VerticalAlignment::Center);
        e.HorizontalAlignment(HorizontalAlignment::Right);
        e.Margin({ 24, 0, 0, 0 });
        Grid::SetColumn(e, 2);
        card.grid.Children().Append(e);
        card.grid.SizeChanged([](IInspectable const& s, SizeChangedEventArgs const& a) { Arrange(s.as<Grid>(), a.NewSize().Width); });
        e.SizeChanged([](IInspectable const& s, SizeChangedEventArgs const&) {   // a longer shortcut or name
            if (const auto grid = s.as<FrameworkElement>().Parent().try_as<Grid>()) Arrange(grid, grid.ActualWidth());
        });
    }
    return card;
}

Card MakeCard(std::wstring const& glyph, std::wstring const& title, std::wstring const& description, UIElement const& control, bool row)
{
    Card card = MakeInside(row ? L"" : glyph, title, description, control);
    card.grid.Style(Named(row ? L"SettingsRow" : L"SettingsCard"));
    card.root = card.grid;
    return card;
}

Card MakeLink(std::wstring const& glyph, std::wstring const& title, std::wstring const& description, std::function<void()> click, bool leaves)
{
    Card card = MakeInside(glyph, title, description, nullptr);
    FontIcon chevron = MakeGlyph(leaves ? L"E8A7" : L"E974", L"CardChevron");
    Grid::SetColumn(chevron, 2);
    card.grid.Children().Append(chevron);
    Button b;
    b.Style(Named(L"SettingsLink"));
    b.Content(card.grid);
    AutomationProperties::SetName(b, title);
    AutomationProperties::SetHelpText(b, description);
    b.Click([click](IInspectable const&, RoutedEventArgs const&) { click(); });
    card.root = b;
    return card;
}

SettingsExpander MakeExpander(std::wstring const& glyph, std::wstring const& title, std::wstring const& description)
{
    SettingsExpander e;
    e.header = MakeInside(glyph, title, description, nullptr);
    e.header.grid.MinHeight(66);
    e.header.grid.Padding({ 0, 10, 0, 10 });
    e.header.grid.Margin({ -1, 0, 0, 0 });   // in line with the cards above and below
    e.rows = StackPanel();
    e.root = Expander();
    e.root.Style(Named(L"SettingsExpander"));
    e.root.Header(e.header.grid);
    e.root.Content(e.rows);
    AutomationProperties::SetName(e.root, title);
    e.header.root = e.root;
    return e;
}

Button MakeButton(std::wstring const& label, std::function<void()> click, bool accent)
{
    Button b;
    b.Content(box_value(label));
    if (accent) b.Style(Named(L"AccentButtonStyle"));
    b.Click([click](IInspectable const&, RoutedEventArgs const&) { click(); });
    return b;
}

FrameworkElement WithState(ToggleSwitch const& toggle)
{
    TextBlock text = MakeText(toggle.IsOn() ? L"On" : L"Off", L"CardTitle");
    text.VerticalAlignment(VerticalAlignment::Center);
    AutomationProperties::SetAccessibilityView(text, Automation::Peers::AccessibilityView::Raw);   // the switch says it itself
    toggle.OnContent(nullptr);
    toggle.OffContent(nullptr);
    toggle.MinWidth(0);
    toggle.Width(40);
    toggle.Toggled([text = make_weak(text)](IInspectable const& s, RoutedEventArgs const&) {
        if (auto t = text.get()) t.Text(s.as<ToggleSwitch>().IsOn() ? L"On" : L"Off");
    });
    toggle.IsEnabledChanged([text = make_weak(text)](IInspectable const& s, DependencyPropertyChangedEventArgs const&) {
        if (auto t = text.get()) t.Style(Named(s.as<ToggleSwitch>().IsEnabled() ? L"CardTitle" : L"CardTitleDisabled"));
    });
    StackPanel row;
    row.Orientation(Orientation::Horizontal);
    row.Spacing(12);
    row.Children().Append(text);
    row.Children().Append(toggle);
    return row;
}

void ShowKeycaps(StackPanel const& into, std::wstring const& hotkey)
{
    into.Children().Clear();
    for (size_t at = 0; at <= hotkey.size();) {
        const size_t end = std::min(hotkey.find(L'+', at), hotkey.size());
        TextBlock name = MakeText(hotkey.substr(at, end - at), L"CardTitle");
        name.HorizontalAlignment(HorizontalAlignment::Center);
        name.VerticalAlignment(VerticalAlignment::Center);
        Border cap;
        cap.Style(Named(L"Keycap"));
        cap.Child(name);
        into.Children().Append(cap);
        at = end + 1;
    }
    AutomationProperties::SetName(into, hotkey);
}

void Flash(Card const& card, bool animate)
{
    Border light;
    light.Style(Named(L"Highlight"));
    const auto pad = card.grid.Padding();
    light.Margin({ -pad.Left, -pad.Top, -pad.Right, -pad.Bottom });
    Grid::SetColumnSpan(light, 3);
    Grid::SetRowSpan(light, 2);
    card.grid.Children().InsertAt(0, light);
    // Without animations it stays as long and then goes at once.
    DoubleAnimationUsingKeyFrames fade;
    for (auto const& [ms, value] : { std::pair{ animate ? 900 : 1500, .25 }, std::pair{ 1500, 0. } }) {
        LinearDoubleKeyFrame k;
        k.KeyTime(KeyTimeHelper::FromTimeSpan(std::chrono::milliseconds(ms)));
        k.Value(value);
        fade.KeyFrames().Append(k);
    }
    Storyboard::SetTarget(fade, light);
    Storyboard::SetTargetProperty(fade, L"Opacity");
    Storyboard board;
    board.Children().Append(fade);
    board.Completed([grid = make_weak(card.grid), light = make_weak(light)](IInspectable const&, IInspectable const&) {
        auto g = grid.get();
        auto l = light.get();
        uint32_t at = 0;
        if (g && l && g.Children().IndexOf(l, at)) g.Children().RemoveAt(at);
    });
    board.Begin();
}
