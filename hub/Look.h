// The suite's look (libs/litelib/appearance.h) on WinUI. Windows' light and dark mode need nothing. For OLED black and a custom
// accent the colors inside the theme's own brushes change, so every stock control follows at once, open or not.
#pragma once
#include "appearance.h"

LiteLook const& Look();   // the app mode's, as of the last LookLoad
void LookLoad();          // reads it again and paints the brushes
winrt::Windows::UI::Color ToColor(unsigned argb);
// [hub] material. Null for solid.
winrt::Microsoft::UI::Xaml::Media::SystemBackdrop MakeBackdrop(std::wstring const& material);
