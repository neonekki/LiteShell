// One setting: its card, the control for its type, and what happens when it changes.
#include "pch.h"
#include "Page.h"

#include <shobjidl.h>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Controls::Primitives;
using namespace Microsoft::UI::Xaml::Media;
using Microsoft::UI::Xaml::Automation::AutomationProperties;
namespace json = Windows::Data::Json;
using Windows::Foundation::IInspectable;

bool IsColor(std::wstring const& v)
{
    return v.size() == 7 && v[0] == L'#' && std::all_of(v.begin() + 1, v.end(), iswxdigit);
}

static unsigned ColorOf(std::wstring const& v) { return 0xFF000000 | wcstoul(v.c_str() + 1, nullptr, 16); }

static std::wstring Trimmed(std::wstring const& v)
{
    const size_t from = v.find_first_not_of(L" \t"), to = v.find_last_not_of(L" \t");
    return from == std::wstring::npos ? L"" : v.substr(from, to - from + 1);
}

static std::vector<std::wstring> Split(std::wstring const& v, wchar_t at)
{
    std::vector<std::wstring> parts;
    for (size_t from = 0; from <= v.size();) {
        const size_t end = std::min(v.find(at, from), v.size());
        parts.push_back(Trimmed(v.substr(from, end - from)));
        from = end + 1;
    }
    return parts;
}

std::wstring TextProblem(json::JsonObject const& item, std::wstring const& text)
{
    const std::wstring v = Trimmed(text), fallback = item.GetNamedString(L"default").c_str();
    if (v.empty()) return fallback.empty() ? L"" : L"This cannot be empty";
    if (v.size() > 2000) return L"This is too long";
    if (v.find(L" ;") != std::wstring::npos || v.find(L"\t;") != std::wstring::npos) return L"Remove the space before ;";   // it starts a comment in the file
    if (!fallback.empty() && fallback[0] == L'#') {   // a list of colors
        const auto colors = Split(v, L',');
        if (colors.size() > 6 || !std::all_of(colors.begin(), colors.end(), IsColor)) return L"Use 1 to 6 colors such as #FF3B30, with commas between them";
    }
    if (item.GetNamedString(L"key") == L"filename_pattern" && v.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos)
        return L"A file name cannot contain \\ / : * ? \" < > |";
    return L"";
}

std::wstring ChoiceLabel(json::JsonObject const& item, std::wstring const& value)
{
    if (auto choices = item.GetNamedArray(L"choices", nullptr))
        for (auto const& c : choices)
            if (c.GetArray().GetStringAt(0) == value) return c.GetArray().GetStringAt(1).c_str();
    return value;
}

// The value a program reads: one it does not know counts as its default.
static std::wstring Checked(json::JsonObject const& item, std::wstring v)
{
    const std::wstring type = item.GetNamedString(L"type").c_str(), fallback = item.GetNamedString(L"default").c_str();
    if (type == L"bool") return IsTrue(v, fallback == L"true") ? L"true" : L"false";
    if (type == L"choice" || type == L"tiles") {
        for (auto const& c : item.GetNamedArray(L"choices"))
            if (!_wcsicmp(c.GetArray().GetStringAt(0).c_str(), v.c_str())) return c.GetArray().GetStringAt(0).c_str();
        return fallback;
    }
    if (type == L"int") {
        wchar_t* end = nullptr;
        const long n = wcstol(v.c_str(), &end, 10);
        if (v.empty() || *end) return fallback;
        return std::to_wstring(std::clamp(n, long(item.GetNamedNumber(L"min")), long(item.GetNamedNumber(L"max"))));
    }
    if (type == L"color") {
        const auto automatic = item.GetNamedArray(L"auto", nullptr);
        return IsColor(v) || (automatic && automatic.GetStringAt(0) == v) ? v : fallback;
    }
    return v;
}

// ---- changes

void HubPage::Change(Setting& s, std::wstring const& value)
{
    if (s.quiet || value == s.value) return;
    s.value = value;
    Save(*s.app, s.section, s.key, value, Live([this, &s] {
        s.value = Checked(s.spec, Settings(*s.app).Get(s.spec));
        s.quiet = true;
        s.show(s.value);
        s.quiet = false;
        ApplyConditions();
        for (auto const& f : onSetting) f();
        Say(InfoBarSeverity::Error, L"\u201C" + s.label + L"\u201D could not be saved. Check that " + SettingsFile(*s.app) + L" can be written.");
    }));
    if (!m_batching) {
        ApplyConditions();
        for (auto const& f : onSetting) f();
    }
}

// `when` in the schema: a setting that has no effect now is disabled, and says what it needs.
void HubPage::ApplyConditions()
{
    for (auto const& s : m_settings) {
        const auto when = s->spec.GetNamedObject(L"when", nullptr);
        if (!when) continue;
        const std::wstring section = when.GetNamedString(L"section").c_str(), key = when.GetNamedString(L"key").c_str();
        const auto other = SchemaItem(*s->app, section, key);
        if (!other) continue;
        std::wstring now;
        for (auto const& o : m_settings)
            if (o->app == s->app && o->section == section && o->key == key) now = o->value;
        if (now.empty()) now = Checked(other, Settings(*s->app).Get(other));
        bool on = false;
        std::wstring needs;
        for (auto const& v : when.GetNamedArray(L"is")) {
            on |= v.GetString() == now;
            needs += (needs.empty() ? L"" : L" or ") + ChoiceLabel(other, v.GetString().c_str());
        }
        if (needs == L"true") needs = L"on";
        if (needs == L"false") needs = L"off";
        s->host.IsEnabled(on);
        s->card.Dim(!on);
        s->card.Describe(on ? s->description : std::wstring(L"Only when ") + other.GetNamedString(L"label").c_str() + L" is " + needs);
    }
}

Setting& HubPage::AddSetting(HubApp const& app, json::JsonObject const& spec, Panel const& into, bool row, SettingLook const& look)
{
    m_settings.push_back(std::make_unique<Setting>());
    Setting& s = *m_settings.back();
    s.app = &app;
    s.spec = spec;
    s.section = spec.GetNamedString(L"section").c_str();
    s.key = spec.GetNamedString(L"key").c_str();
    s.type = look.type ? look.type : spec.GetNamedString(L"type").c_str();
    s.label = look.label ? look.label : spec.GetNamedString(L"label").c_str();
    s.description = spec.GetNamedString(L"description", L"").c_str();
    s.value = Checked(spec, Settings(app).Get(spec));
    s.host = ContentControl();
    s.host.IsTabStop(false);
    s.card = MakeCard(look.glyph ? look.glyph : spec.GetNamedString(L"glyph", L"").c_str(), s.label, s.description, s.host, row);
    MakeControl(s);
    if (auto c = s.host.Content().try_as<DependencyObject>()) {
        if (AutomationProperties::GetName(c).empty()) AutomationProperties::SetName(c, s.label);
        AutomationProperties::SetHelpText(c, s.description);
    }
    s.quiet = true;
    s.show(s.value);
    s.quiet = false;
    into.Children().Append(s.card.root);
    if (s.repaint) onLook.push_back([&s] { s.repaint(); });
    return s;
}

void HubPage::AddSchema(HubApp const& app)
{
    bool titled = false;
    for (auto const& g : Schema(app).GetNamedArray(L"groups")) {
        const auto group = g.GetObject();
        const std::wstring title = group.GetNamedString(L"title").c_str();
        if (group.GetNamedBoolean(L"collapsed", false)) {
            const auto e = MakeExpander(group.GetNamedString(L"glyph", L"").c_str(), title, L"");
            // Its rows are made when it first opens.
            auto fill = [this, &app, group, rows = e.rows, inside = e.root] {
                for (auto const& i : group.GetNamedArray(L"items")) {
                    Setting& s = AddSetting(app, i.GetObject(), rows, true);
                    Mark(s.Id(), s.card, inside);
                }
                ApplyConditions();
            };
            std::wstring id;
            for (auto const& i : group.GetNamedArray(L"items")) {
                id = std::wstring(app.id) + L"." + i.GetObject().GetNamedString(L"section").c_str() + L"." + i.GetObject().GetNamedString(L"key").c_str();
                m_places[id] = { {}, e.root, fill };
            }
            e.root.Expanding(Live([this, id](Expander const&, ExpanderExpandingEventArgs const&) {
                if (const auto fill = m_places[id].fill) fill();
            }));
            if (titled) e.root.Margin({ 0, 20, 0, 0 });
            titled = false;
            Add(e.root);
            continue;
        }
        Group(title);
        titled = true;
        for (auto const& i : group.GetNamedArray(L"items")) {
            Setting& s = AddSetting(app, i.GetObject(), body, false);
            if (s.type == L"tiles" && s.label == title) s.card.title.Visibility(Visibility::Collapsed);
            Mark(s.Id(), s.card);
        }
    }
    ApplyConditions();
}

void HubPage::AddReset(HubApp const& app, std::wstring const& label, std::wstring const& description)
{
    Card card = MakeCard(L"E777", label, description, MakeButton(L"Reset", Live([this, &app] { ResetAll(app); })));
    card.root.Margin({ 0, 20, 0, 0 });
    Mark(std::wstring(app.id) + L".reset", card);
    Add(card.root);
}

fire_and_forget HubPage::ResetAll(HubApp const& app)
{
    auto alive = shared_from_this();
    if (!co_await Ask(L"Reset these settings?", L"Every setting on this page goes back to its default.", L"Reset")) co_return;
    m_batching = true;
    for (auto const& g : Schema(app).GetNamedArray(L"groups"))
        for (auto const& i : g.GetObject().GetNamedArray(L"items")) {
            const auto item = i.GetObject();
            const std::wstring section = item.GetNamedString(L"section").c_str(), key = item.GetNamedString(L"key").c_str(),
                               fallback = item.GetNamedString(L"default").c_str();
            Setting* shown = nullptr;
            for (auto const& s : m_settings)
                if (s->app == &app && s->section == section && s->key == key) shown = s.get();
            if (!shown) {
                if (Settings(app).Get(item) != fallback) Save(app, section, key, fallback);
                continue;
            }
            Change(*shown, fallback);
            shown->quiet = true;
            shown->show(fallback);
            shown->quiet = false;
        }
    m_batching = false;
    ApplyConditions();
    for (auto const& f : onSetting) f();
}

// ---- the controls

static std::wstring PickFolder(std::wstring const& start)
{
    auto dialog = try_create_instance<IFileOpenDialog>(CLSID_FileOpenDialog);
    if (!dialog) return L"";
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    com_ptr<IShellItem> folder;
    if (SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(folder.put())))) dialog->SetFolder(folder.get());
    com_ptr<IShellItem> picked;
    PWSTR path = nullptr;
    if (FAILED(dialog->Show(HubWindow())) || FAILED(dialog->GetResult(picked.put())) || FAILED(picked->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        return L"";
    std::wstring out = path;
    CoTaskMemFree(path);
    return out;
}

static Button IconButton(const wchar_t* glyph, std::wstring const& name, std::function<void()> click)
{
    FontIcon icon;
    icon.Glyph(glyph);
    icon.FontSize(14);
    Button b = MakeButton(L"", std::move(click));
    b.Content(icon);
    b.Style(Named(L"SubtleButtonStyle"));
    AutomationProperties::SetName(b, name);
    ToolTipService::SetToolTip(b, box_value(name));
    return b;
}

static Border Swatch(unsigned argb, double size = 20)
{
    Border b;
    b.Style(Named(L"Swatch"));
    b.Width(size);
    b.Height(size);
    b.Background(SolidColorBrush(ToColor(argb)));
    return b;
}

static constexpr size_t kRecent = 6;   // the last used colors, shared by every color setting

static std::vector<std::wstring> RecentColors()
{
    auto colors = Split(Settings(kSuite).Get(L"hub", L"recent_colors", L""), L',');
    std::erase_if(colors, [](std::wstring const& c) { return !IsColor(c); });
    return colors;
}

static void RememberColor(std::wstring const& color)
{
    auto colors = RecentColors();
    std::erase_if(colors, [&](std::wstring const& c) { return !_wcsicmp(c.c_str(), color.c_str()); });
    colors.insert(colors.begin(), color);
    if (colors.size() > kRecent) colors.resize(kRecent);
    std::wstring list;
    for (auto const& c : colors) list += (list.empty() ? L"" : L",") + c;
    Save(kSuite, L"hub", L"recent_colors", list);
}

// The keys LiteSnip can take as a shortcut (hotkey_spec.cpp).
static std::vector<std::wstring> const& ShortcutKeys()
{
    static const std::vector<std::wstring> keys = [] {
        std::vector<std::wstring> k;
        for (wchar_t c = L'A'; c <= L'Z'; ++c) k.emplace_back(1, c);
        for (wchar_t c = L'0'; c <= L'9'; ++c) k.emplace_back(1, c);
        for (int i = 1; i <= 24; ++i) k.push_back(L"F" + std::to_wstring(i));
        for (auto name : { L"PrintScreen", L"Pause", L"Insert", L"Delete", L"Home", L"End", L"PageUp", L"PageDown", L"Space" }) k.push_back(name);
        return k;
    }();
    return keys;
}

static StackPanel Row(double spacing)
{
    StackPanel p;
    p.Orientation(Orientation::Horizontal);
    p.Spacing(spacing);
    return p;
}

// A flyout whose content is made each time it opens, so it always starts from the current value.
static Flyout MakeFlyout(std::function<UIElement(Flyout const&)> content)
{
    Flyout f;
    f.ShouldConstrainToRootBounds(false);
    f.Placement(FlyoutPlacementMode::BottomEdgeAlignedRight);
    f.Opening([content](IInspectable const& s, IInspectable const&) { s.as<Flyout>().Content(content(s.as<Flyout>())); });
    return f;
}

void HubPage::MakeControl(Setting& s)
{
    Setting* const p = &s;   // the page owns the setting, and Live keeps the page

    if (s.type == L"bool") {
        ToggleSwitch ts;
        ts.Toggled(Live([this, p](IInspectable const& o, RoutedEventArgs const&) { Change(*p, o.as<ToggleSwitch>().IsOn() ? L"true" : L"false"); }));
        AutomationProperties::SetName(ts, s.label);
        AutomationProperties::SetHelpText(ts, s.description);
        s.show = [ts](std::wstring const& v) { ts.IsOn(v == L"true"); };
        s.host.Content(WithState(ts));
        return;
    }

    if (s.type == L"choice") {
        ComboBox box;
        box.MinWidth(180);
        std::vector<std::wstring> values;
        for (auto const& c : s.spec.GetNamedArray(L"choices")) {
            values.push_back(c.GetArray().GetStringAt(0).c_str());
            box.Items().Append(box_value(c.GetArray().GetStringAt(1)));
        }
        box.SelectionChanged(Live([this, p, values](IInspectable const& o, SelectionChangedEventArgs const&) {
            const int i = o.as<ComboBox>().SelectedIndex();
            if (i >= 0) Change(*p, values[size_t(i)]);
        }));
        s.show = [box, values](std::wstring const& v) { box.SelectedIndex(int32_t(std::find(values.begin(), values.end(), v) - values.begin())); };
        s.host.Content(box);
        return;
    }

    if (s.type == L"tiles") {
        // The pictures need the card's whole width.
        GridView view;
        view.SelectionMode(ListViewSelectionMode::Single);
        view.Margin({ 0, 0, -8, -8 });   // the tiles' own distance
        view.Padding({ 0, 0, 0, 0 });
        ScrollViewer::SetVerticalScrollMode(view, ScrollMode::Disabled);
        ScrollViewer::SetVerticalScrollBarVisibility(view, ScrollBarVisibility::Disabled);
        std::vector<std::wstring> values;
        std::vector<Border> pictures;
        for (auto const& c : s.spec.GetNamedArray(L"choices")) {
            values.push_back(c.GetArray().GetStringAt(0).c_str());
            Border picture;
            picture.Width(200);
            picture.Height(120);
            picture.CornerRadius(CornerRadiusHelper::FromUniformRadius(4));
            pictures.push_back(picture);
            TextBlock name = MakeText(c.GetArray().GetStringAt(1).c_str(), L"CardTitle");
            name.Margin({ 4, 8, 4, 4 });
            StackPanel content;
            content.Margin({ 6, 6, 6, 4 });
            content.Children().Append(picture);
            content.Children().Append(name);
            GridViewItem item;
            item.Style(Named(L"Tile"));
            item.Content(content);
            AutomationProperties::SetName(item, c.GetArray().GetStringAt(1));
            view.Items().Append(item);
        }
        view.SelectionChanged(Live([this, p, values](IInspectable const& o, SelectionChangedEventArgs const&) {
            const int i = o.as<GridView>().SelectedIndex();
            if (i >= 0) Change(*p, values[size_t(i)]);
            else p->show(p->value);   // Ctrl+click takes a selection away
        }));
        const std::wstring id = s.key == L"theme" ? s.key : std::wstring(s.app->id) + L"." + s.key;
        s.repaint = [pictures, values, id] {
            const PreviewState state = CurrentPreview();
            for (size_t i = 0; i < values.size(); ++i) pictures[i].Child(MakeTilePicture(id, values[i], state));
        };
        s.repaint();
        s.show = [view, values](std::wstring const& v) { view.SelectedIndex(int32_t(std::find(values.begin(), values.end(), v) - values.begin())); };
        s.card.Below();
        s.host.Content(view);
        return;
    }

    if (s.type == L"int") {
        Slider slider;
        slider.Width(180);
        slider.Minimum(s.spec.GetNamedNumber(L"min"));
        slider.Maximum(s.spec.GetNamedNumber(L"max"));
        slider.IsThumbToolTipEnabled(false);   // the number is beside it
        TextBlock number = MakeText(L"", L"CardTitle");
        number.VerticalAlignment(VerticalAlignment::Center);
        const std::wstring unit = s.spec.GetNamedString(L"unit", L"").c_str();
        slider.ValueChanged(Live([this, p, number = make_weak(number), unit](IInspectable const&, RangeBaseValueChangedEventArgs const& a) {
            const std::wstring v = std::to_wstring(std::lround(a.NewValue()));
            if (auto t = number.get()) t.Text(v + unit);
            Change(*p, v);
        }));
        AutomationProperties::SetName(slider, s.label);
        s.show = [slider, number, unit](std::wstring const& v) {
            slider.Value(_wtoi(v.c_str()));
            number.Text(v + unit);
        };
        StackPanel row = Row(12);
        row.Children().Append(number);
        row.Children().Append(slider);
        s.host.Content(row);
        return;
    }

    if (s.type == L"color") {
        StackPanel face = Row(8);
        TextBlock name = MakeText(L"", L"CardTitle");
        ContentControl swatch;
        swatch.IsTabStop(false);
        face.Children().Append(swatch);
        face.Children().Append(name);
        const auto automatic = s.spec.GetNamedArray(L"auto", nullptr);
        const std::wstring autoValue = automatic ? automatic.GetStringAt(0).c_str() : L"", autoLabel = automatic ? automatic.GetStringAt(1).c_str() : L"";
        auto paint = [swatch, name, autoValue, autoLabel, label = s.label](std::wstring const& v) {
            const bool own = v != autoValue;
            swatch.Content(Swatch(own ? ColorOf(v) : 0xFF000000 | Look().accent));
            name.Text(own ? v : autoLabel);
        };
        DropDownButton button;
        button.Content(face);
        button.Flyout(MakeFlyout([this, p, autoValue, autoLabel](Flyout const& flyout) -> UIElement {
            StackPanel panel;
            panel.Spacing(12);
            panel.Width(312);
            ColorPicker picker;
            RadioButtons mode;
            auto pick = Live([this, p](std::wstring const& v) {
                Change(*p, v);
                p->show(v);
            });
            if (!autoValue.empty()) {
                for (auto const& label : { autoLabel, std::wstring(L"Custom color") }) mode.Items().Append(box_value(label));
                mode.SelectedIndex(p->value == autoValue ? 0 : 1);
                panel.Children().Append(mode);
            }
            const auto recent = RecentColors();
            if (!recent.empty()) {
                panel.Children().Append(MakeText(L"Recent colors", L"CardText"));
                StackPanel row = Row(8);
                for (auto const& c : recent) {
                    Button b = MakeButton(L"", [picker = make_weak(picker), c] { if (auto q = picker.get()) q.Color(ToColor(ColorOf(c))); });
                    b.Padding({ 4, 4, 4, 4 });
                    b.Content(Swatch(ColorOf(c), 28));
                    AutomationProperties::SetName(b, c);
                    row.Children().Append(b);
                }
                panel.Children().Append(row);
            }
            picker.IsAlphaEnabled(false);
            picker.IsColorPreviewVisible(false);
            picker.IsColorChannelTextInputVisible(false);
            picker.Color(ToColor(p->value == autoValue ? 0xFF000000 | Look().accent : ColorOf(p->value)));
            picker.ColorChanged([pick, mode = make_weak(mode)](ColorPicker const&, ColorChangedEventArgs const& a) {
                wchar_t v[8];
                swprintf_s(v, L"#%02X%02X%02X", a.NewColor().R, a.NewColor().G, a.NewColor().B);
                pick(v);
                if (auto m = mode.get(); m && m.Items().Size()) m.SelectedIndex(1);
            });
            mode.SelectionChanged([pick, autoValue, picker = make_weak(picker)](IInspectable const& o, SelectionChangedEventArgs const&) {
                const auto q = picker.get();
                if (!q) return;
                wchar_t v[8];
                swprintf_s(v, L"#%02X%02X%02X", q.Color().R, q.Color().G, q.Color().B);
                pick(o.as<RadioButtons>().SelectedIndex() == 0 ? autoValue : v);
            });
            panel.Children().Append(picker);
            (void)flyout;
            return panel;
        }));
        button.Flyout().Closed(Live([p, autoValue](IInspectable const&, IInspectable const&) {
            const auto recent = RecentColors();
            if (p->value != autoValue && (recent.empty() || recent[0] != p->value)) RememberColor(p->value);
        }));
        s.show = paint;
        s.repaint = [p] { p->show(p->value); };   // the accent may have changed
        s.host.Content(button);
        return;
    }

    if (s.type == L"folder") {
        Button browse = MakeButton(L"Browse", Live([this, p] {
            const std::wstring picked = PickFolder(ExpandPath(p->value));
            if (picked.empty()) return;
            Change(*p, picked);
            p->show(picked);
        }));
        AutomationProperties::SetName(browse, s.label + L", browse");
        s.show = [p](std::wstring const& v) {
            p->description = ExpandPath(v);
            p->card.Describe(p->description);
        };
        s.host.Content(browse);
        return;
    }

    if (s.type == L"folders") {
        StackPanel all, list;
        all.Spacing(8);
        list.Spacing(4);
        auto set = Live([this, p](std::vector<std::wstring> const& folders) {
            std::wstring v;
            for (auto const& f : folders) v += (v.empty() ? L"" : L";") + f;
            Change(*p, v);
            p->show(v);
        });
        auto folders = [](std::wstring const& v) {
            auto f = Split(v, L';');
            std::erase(f, L"");
            return f;
        };
        s.show = [list, set, folders](std::wstring const& v) {
            list.Children().Clear();
            for (auto const& f : folders(v)) {
                StackPanel row = Row(8);
                TextBlock path = MakeText(f, L"CardText");
                path.VerticalAlignment(VerticalAlignment::Center);
                path.MaxWidth(320);
                row.HorizontalAlignment(HorizontalAlignment::Right);
                row.Children().Append(path);
                row.Children().Append(IconButton(L"\uE711", L"Remove " + f, [set, folders, v, f] {
                    auto rest = folders(v);
                    std::erase(rest, f);
                    set(rest);
                }));
                list.Children().Append(row);
            }
            list.Visibility(list.Children().Size() ? Visibility::Visible : Visibility::Collapsed);
        };
        Button add = MakeButton(L"Add a folder", Live([p, set, folders] {
            const std::wstring picked = PickFolder(L"");
            auto now = folders(p->value);
            if (picked.empty() || std::find(now.begin(), now.end(), picked) != now.end()) return;
            now.push_back(picked);
            set(now);
        }));
        add.HorizontalAlignment(HorizontalAlignment::Right);
        all.Children().Append(add);
        all.Children().Append(list);
        s.host.Content(all);
        return;
    }

    if (s.type == L"hotkey") {
        StackPanel row = Row(12), caps = Row(4);
        Button change = MakeButton(L"Change", [] {});
        change.VerticalAlignment(VerticalAlignment::Center);
        AutomationProperties::SetName(change, L"Change the shortcut: " + s.label);
        change.Flyout(MakeFlyout([this, p](Flyout const& flyout) -> UIElement {
            static const std::wstring kMods[] = { L"Win", L"Ctrl", L"Alt", L"Shift" };
            const auto now = Split(p->value, L'+');
            StackPanel panel, mods = Row(4);
            panel.Spacing(12);
            std::vector<CheckBox> boxes;
            for (auto const& m : kMods) {
                CheckBox b;
                b.Content(box_value(m));
                b.MinWidth(68);
                b.IsChecked(std::any_of(now.begin(), now.end(), [&](std::wstring const& t) { return !_wcsicmp(t.c_str(), m.c_str()); }));
                boxes.push_back(b);
                mods.Children().Append(b);
            }
            ComboBox key;
            key.Header(box_value(L"Key"));
            key.HorizontalAlignment(HorizontalAlignment::Stretch);
            auto const& keys = ShortcutKeys();
            for (size_t i = 0; i < keys.size(); ++i) {
                key.Items().Append(box_value(keys[i]));
                if (!_wcsicmp(keys[i].c_str(), now.back().c_str())) key.SelectedIndex(int32_t(i));
            }
            TextBlock hint = MakeText(L"A letter, number or Space needs Win, Ctrl or Alt", L"CardText");
            hint.MaxWidth(280);
            Button save;
            save.Content(box_value(L"Save"));
            save.Style(Named(L"AccentButtonStyle"));
            save.HorizontalAlignment(HorizontalAlignment::Stretch);
            // Weak: the handlers below belong to these same controls.
            std::vector<weak_ref<CheckBox>> weakBoxes(boxes.begin(), boxes.end());
            auto read = [weakBoxes, key = make_weak(key)]() -> std::wstring {
                std::wstring v;
                bool strong = false;
                for (size_t i = 0; i < weakBoxes.size(); ++i) {
                    const auto b = weakBoxes[i].get();
                    if (!b || !b.IsChecked() || !b.IsChecked().Value()) continue;
                    v += kMods[i] + L"+";
                    strong |= i != 3;
                }
                const auto k = key.get();
                if (!k || k.SelectedIndex() < 0) return L"";
                const std::wstring name = ShortcutKeys()[size_t(k.SelectedIndex())];
                return (name.size() == 1 || name == L"Space") && !strong ? L"" : v + name;
            };
            auto check = [read, save = make_weak(save), hint = make_weak(hint)] {
                const bool ok = !read().empty();
                if (auto b = save.get()) b.IsEnabled(ok);
                if (auto h = hint.get()) h.Visibility(ok ? Visibility::Collapsed : Visibility::Visible);
            };
            for (auto const& b : boxes) b.Click([check](IInspectable const&, RoutedEventArgs const&) { check(); });
            key.SelectionChanged([check](IInspectable const&, SelectionChangedEventArgs const&) { check(); });
            save.Click(Live([this, p, read, flyout = make_weak(flyout)](IInspectable const&, RoutedEventArgs const&) {
                const std::wstring v = read();
                if (v.empty()) return;
                Change(*p, v);
                p->show(v);
                if (auto f = flyout.get()) f.Hide();
            }));
            panel.Children().Append(mods);
            panel.Children().Append(key);
            panel.Children().Append(hint);
            panel.Children().Append(save);
            check();
            return panel;
        }));
        s.show = [caps](std::wstring const& v) { ShowKeycaps(caps, v); };
        row.Children().Append(caps);
        row.Children().Append(change);
        s.host.Content(row);
        return;
    }

    // text
    TextBox box;
    box.Width(240);
    StackPanel all;
    TextBlock problem = MakeText(L"", L"CardTextError");
    problem.Visibility(Visibility::Collapsed);
    problem.MaxWidth(240);
    auto check = [p, problem = make_weak(problem)](std::wstring const& text, bool finished) {
        const std::wstring wrong = TextProblem(p->spec, text);
        const auto t = problem.get();
        if (t && (finished || wrong.empty())) {   // not while half of it is typed
            t.Text(wrong);
            t.Visibility(wrong.empty() ? Visibility::Collapsed : Visibility::Visible);
            if (!wrong.empty())
                if (auto peer = Automation::Peers::FrameworkElementAutomationPeer::FromElement(t)) peer.RaiseAutomationEvent(Automation::Peers::AutomationEvents::LiveRegionChanged);
        }
        return wrong.empty();
    };
    AutomationProperties::SetLiveSetting(problem, Automation::Peers::AutomationLiveSetting::Polite);
    box.TextChanged(Live([this, p, check](IInspectable const& o, TextChangedEventArgs const&) {
        const std::wstring v = o.as<TextBox>().Text().c_str();
        if (!p->quiet && check(v, false)) Change(*p, Trimmed(v));
    }));
    box.LostFocus(Live([check](IInspectable const& o, RoutedEventArgs const&) { check(o.as<TextBox>().Text().c_str(), true); }));
    AutomationProperties::SetName(box, s.label);
    AutomationProperties::SetHelpText(box, s.description);
    s.show = [box](std::wstring const& v) { box.Text(v); };
    all.Children().Append(box);
    all.Children().Append(problem);
    s.host.Content(all);
}
