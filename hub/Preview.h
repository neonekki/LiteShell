// Stub until agent hub-art's file replaces it. Pictures drawn with shapes, no bitmaps except the wallpaper.
#pragma once
#include "appearance.h"

struct PreviewState {
    LiteLook system, app;                          // from appearance.h
    std::wstring startLayout, startMaterial;       // values of [look] layout, material
    std::wstring barShape, barMaterial, barTint, barIndicator;
    int barTintStrength = 40;
    bool startCompact = false, clockTimeOnly = false, clockSemibold = false;
    bool startOn = true, barOn = true, snipOn = true;
};
enum class Scene { Desktop, Start, Taskbar, Screenshot };
struct Preview {
    winrt::Microsoft::UI::Xaml::FrameworkElement root{ nullptr };
    std::function<void(PreviewState const&)> update;   // changes the picture in place
};
// Desktop: `clicked` gets Scene::Start, Taskbar or Screenshot; its areas are real buttons with names. The others ignore it.
Preview MakePreview(Scene scene, PreviewState const& state, std::function<void(Scene)> clicked);
// The picture inside a choice tile: ("litestart.layout", "classic"), ("litebar.shape", "floating"), ("litebar.indicator", "dot"), ("theme", "oled")...
winrt::Microsoft::UI::Xaml::FrameworkElement MakeTilePicture(std::wstring const& setting, std::wstring const& value, PreviewState const& state);
