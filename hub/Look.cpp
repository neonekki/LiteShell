#include "pch.h"
#include "Look.h"

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Media;
namespace backdrops = Microsoft::UI::Composition::SystemBackdrops;

static LiteLook g_look;

LiteLook const& Look() { return g_look; }

Windows::UI::Color ToColor(unsigned argb)
{
    return { BYTE(argb >> 24), BYTE(argb >> 16), BYTE(argb >> 8), BYTE(argb) };
}

static void Paint(ResourceDictionary const& theme, const wchar_t* brush, unsigned argb)
{
    if (auto b = theme.TryLookup(box_value(brush)).try_as<SolidColorBrush>()) b.Color(ToColor(argb));
}

static void Paint(ResourceDictionary const& theme, const wchar_t* brush, LiteMaterial const& m)
{
    auto b = theme.TryLookup(box_value(brush)).try_as<AcrylicBrush>();
    if (!b) return;
    b.TintColor(ToColor(0xFF000000 | m.tint));
    b.TintOpacity(m.tintOpacity);
    b.TintLuminosityOpacity(box_value(double(m.luminosity)).as<Windows::Foundation::IReference<double>>());
    b.FallbackColor(ToColor(0xFF000000 | m.solid));
}

// kLiteDark is WinUI's own dark theme, so painting it takes OLED black back.
static void PaintSurfaces(ResourceDictionary const& dark, LiteColors const& c)
{
    Paint(dark, L"SolidBackgroundFillColorBaseBrush", c.panel.solid == 0x1C1C1C ? 0xFF202020 : 0xFF000000 | c.panel.solid);
    Paint(dark, L"CardBackgroundFillColorDefaultBrush", c.card);
    Paint(dark, L"CardStrokeColorDefaultBrush", c.cardStroke);
    Paint(dark, L"DividerStrokeColorDefaultBrush", c.divider);
    Paint(dark, L"SurfaceStrokeColorFlyoutBrush", c.flyoutStroke);
    Paint(dark, L"SubtleFillColorSecondaryBrush", c.hover);
    Paint(dark, L"SubtleFillColorTertiaryBrush", c.pressed);
    Paint(dark, L"ControlFillColorInputActiveBrush", c.field);
    Paint(dark, L"AcrylicBackgroundFillColorDefaultBrush", c.flyout);
    Paint(dark, L"AcrylicInAppFillColorDefaultBrush", c.flyout);
}

static void PaintAccent(ResourceDictionary const& theme, LiteLook const& look)
{
    const unsigned fill = 0xFF000000 | look.accent, text = 0xFF000000 | look.accentText;
    for (auto key : { L"AccentFillColorDefaultBrush", L"AccentFillColorSecondaryBrush", L"AccentFillColorTertiaryBrush",
                      L"AccentFillColorSelectedTextBackgroundBrush", L"SystemFillColorAttentionBrush",
                      L"SystemControlHighlightAccentBrush", L"SystemControlForegroundAccentBrush" })
        Paint(theme, key, fill);
    for (auto key : { L"AccentTextFillColorPrimaryBrush", L"AccentTextFillColorSecondaryBrush", L"AccentTextFillColorTertiaryBrush" })
        Paint(theme, key, text);
    // The line under a focused text box.
    if (auto line = theme.TryLookup(box_value(L"TextControlElevationBorderFocusedBrush")).try_as<LinearGradientBrush>())
        for (auto const& stop : line.GradientStops())
            if (stop.Offset() == 1.0 || line.GradientStops().Size() == 1) stop.Color(ToColor(fill));
}

void LookLoad()
{
    static bool surfaces, accent;   // painted before, so Windows' own must be painted back
    LiteLookLoad(LITE_MODE_APP, &g_look);
    if (g_look.highContrast) return;
    wchar_t path[MAX_PATH];
    unsigned custom = 0;
    bool hasCustom = false;
    if (LiteSuiteSettingsFile(path, MAX_PATH)) {
        IniDoc d;
        IniInit(&d);
        hasCustom = IniLoadFile(&d, path) == INI_OK && IniGetColor(&d, L"appearance", L"accent", &custom);
        IniFree(&d);
    }
    if (!g_look.oled && !surfaces && !hasCustom && !accent) return;
    const auto themes = Application::Current().Resources().MergedDictionaries().GetAt(0).ThemeDictionaries();
    const auto dark = themes.Lookup(box_value(L"Default")).as<ResourceDictionary>();
    if (g_look.oled || surfaces) PaintSurfaces(dark, g_look.oled ? kLiteOled : kLiteDark);
    if (hasCustom || accent) PaintAccent(g_look.light ? themes.Lookup(box_value(L"Light")).as<ResourceDictionary>() : dark, g_look);
    surfaces |= g_look.oled;
    accent |= hasCustom;
}

// WinUI's Mica and acrylic cannot be tinted, and OLED black needs its own tint.
struct OledBackdrop : SystemBackdropT<OledBackdrop>
{
    explicit OledBackdrop(std::wstring const& material) : m_material(material) {}

    void OnTargetConnected(Microsoft::UI::Composition::ICompositionSupportsSystemBackdrop const& target, XamlRoot const& root)
    {
        SystemBackdropT<OledBackdrop>::OnTargetConnected(target, root);
        const LiteMaterial& m = kLiteOled.panel;
        auto start = [&](auto const& c) {
            c.TintColor(ToColor(0xFF000000 | m.tint));
            c.TintOpacity(m.tintOpacity);
            c.LuminosityOpacity(m.luminosity);
            c.FallbackColor(ToColor(0xFF000000 | m.solid));
            c.SetSystemBackdropConfiguration(GetDefaultSystemBackdropConfiguration(target, root));
            c.AddSystemBackdropTarget(target);
            m_controller = c;
        };
        if (m_material == L"acrylic") {
            start(backdrops::DesktopAcrylicController{});
        } else {
            backdrops::MicaController mica;
            mica.Kind(m_material == L"mica_alt" ? backdrops::MicaKind::BaseAlt : backdrops::MicaKind::Base);
            start(mica);
        }
    }

    void OnTargetDisconnected(Microsoft::UI::Composition::ICompositionSupportsSystemBackdrop const& target)
    {
        SystemBackdropT<OledBackdrop>::OnTargetDisconnected(target);
        if (m_controller) m_controller.Close();
        m_controller = nullptr;
    }

private:
    std::wstring m_material;
    Windows::Foundation::IClosable m_controller{ nullptr };
};

SystemBackdrop MakeBackdrop(std::wstring const& material)
{
    if (material == L"solid") return nullptr;
    if (g_look.oled) return make<OledBackdrop>(material);
    if (material == L"acrylic") return DesktopAcrylicBackdrop();
    MicaBackdrop mica;
    if (material == L"mica_alt") mica.Kind(backdrops::MicaKind::BaseAlt);
    return mica;
}
