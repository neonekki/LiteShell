// The Hub's pictures: the desktop, Start, the taskbar and a screenshot as the current settings make them look.
#pragma once

#include "appearance.h"

struct PreviewState {
    LiteLook system, app;                          // from libs/litelib/appearance.h
    std::wstring startLayout, startStyle, startMaterial;  // values of LiteStart's [look] layout, style, material
    std::wstring barShape, barMaterial, barTint, barIndicator;
    std::wstring snipStyle, snipMaterial;          // values of LiteSnip's [ui] style, bar_style
    int barTintStrength = 40;
    bool startCompact = false, clockTimeOnly = false, clockSemibold = false;
    bool startOn = true, barOn = true, snipOn = true;
    bool startInstalled = true, barInstalled = true, snipInstalled = true;
};

enum class Scene { Desktop, Start, Taskbar, Screenshot };

struct Preview {
    winrt::Microsoft::UI::Xaml::FrameworkElement root{ nullptr };
    std::function<void(PreviewState const&)> update;   // changes the picture in place
};

// Desktop: clicked gets Scene::Start, Taskbar or Screenshot. The other scenes have nothing to click.
Preview MakePreview(Scene scene, PreviewState const& state, std::function<void(Scene)> clicked);

// The picture in a choice tile, 200 x 120: ("litestart.layout", "bar"), ("litebar.shape", "islands"),
// ("litebar.indicator", "dot"), ("theme", "oled"). An empty element when there is none.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeTilePicture(std::wstring const& setting, std::wstring const& value, PreviewState const& state);

// Forces a wallpaper check (called on activation or WM_SETTINGCHANGE).
void RefreshWallpaper();
