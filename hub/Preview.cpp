// Stub until agent hub-art's file replaces it: an empty plate of the right size.
#include "pch.h"
#include "Preview.h"
#include "Cards.h"

using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;

static Border Plate(double height)
{
    Border b;
    b.Style(Named(L"Keycap"));
    b.Height(height);
    return b;
}

Preview MakePreview(Scene scene, PreviewState const&, std::function<void(Scene)>) { return { Plate(scene == Scene::Desktop ? 320 : 180), {} }; }
FrameworkElement MakeTilePicture(std::wstring const&, std::wstring const&, PreviewState const&) { return Plate(120); }
