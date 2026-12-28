// LiteBar's plain rules: what settings.ini means, where the islands are, what fills a plate.
// The root build compiles and runs it; tests\test.cmd too.
#include <windows.h>
#include <stdio.h>
#include "../look.h"
#pragma comment(lib, "user32.lib")

static int g_fail = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); g_fail++; } } while (0)

static BarSettings Read(const wchar_t* text)
{
    IniDoc d;
    IniInit(&d);
    IniLoadText(&d, text);
    const BarSettings s = BarSettingsFrom(&d);
    IniFree(&d);
    return s;
}

static void TestSettings()
{
    CHECK(Read(L"").WindowsLook() && Read(L"").enabled);

    BarSettings s = Read(L"[general]\nenabled=false\n[bar]\nmaterial=tinted\ntint=#D13438\ntint_strength=70\nshape=islands\n"
                         L"[apps]\nindicator=dot\n[clock]\ntime_only=true\nsemibold=true\n[preview]\nmode=color\ncolor=#203040\nopacity=50\n");
    CHECK(!s.enabled && s.material == MATERIAL_TINTED && !s.tintAccent && s.tint == 0xD13438 && s.tintStrength == 70);
    CHECK(s.shape == SHAPE_ISLANDS && s.indicator == INDICATOR_DOT && s.timeOnly && s.semibold);
    CHECK(s.preview == PREVIEW_COLOR && s.previewColor == 0x203040 && s.previewOpacity == 50);
    CHECK(s.OwnBar() && !s.WindowsLook());

    // Nonsense and the alpha's keys mean Windows' own look; a number out of range stops at the limit.
    CHECK(Read(L"[bar]\nmaterial=glass\nshape=7\n[taskbar]\ncolor=#FFFFFF\nopacity=20\n[apps]\nindicator=\n").WindowsLook());
    s = Read(L"[bar]\nmaterial=tinted\ntint=accent\ntint_strength=250\n");
    CHECK(s.tintAccent && s.tintStrength == 100);
    CHECK(!Read(L"[clock]\nsemibold=true\n").WindowsLook() && !Read(L"[clock]\nsemibold=true\n").OwnBar());
}

static void TestIslands()
{
    // Centered buttons and the tray: two plates, 2 wider on both sides, never closer than 8 to the screen's edge.
    std::vector<Span> r = Islands({ { 900, 1200 }, { 444, 488 }, { 400, 444 }, { 488, 532 } }, 1200);
    CHECK(SameSpans(r, { { 398, 534 }, { 898, 1192 } }));
    CHECK(SameSpans(Islands({ { 0, 44 }, { 68, 112 } }, 1200), { { 8, 114 } }));                 // a gap of 24 stays together
    CHECK(SameSpans(Islands({ { 20, 64 }, { 89, 133 } }, 1200), { { 18, 66 }, { 87, 135 } }));   // 25 does not
    CHECK(SameSpans(Islands({ { 100, 300 }, { 120, 160 } }, 1200), { { 98, 302 } }));            // one inside another
    CHECK(SameSpans(Islands({ { 100, 144 }, { 500, 500 }, { -9000, -8956 }, { 1300, 1344 } }, 1200), { { 98, 146 } }));   // hidden or parked
    CHECK(Islands({}, 1200).empty());
}

static void TestFills()
{
    LiteLook look = {};
    look.c = kLiteDark;
    look.transparency = true;
    look.accent = 0x60CDFF;
    BarSettings s;
    s.material = MATERIAL_ACRYLIC;
    CHECK(PlateFillFor(s, look).kind == PlateFill::ACRYLIC && PlateFillFor(s, look).m.tint == kLiteDark.panel.tint);
    s.material = MATERIAL_CLEAR;
    CHECK(PlateFillFor(s, look).kind == PlateFill::NONE);
    s.material = MATERIAL_SOLID;
    CHECK(PlateFillFor(s, look).kind == PlateFill::SOLID);

    // Whatever the tint, Windows' white or black text reads on it.
    s.material = MATERIAL_TINTED;
    s.tintStrength = 100;
    CHECK(LiteContrast(PlateFillFor(s, look).m.solid, 0xFFFFFF) >= 4.5f);
    s.tintAccent = false;
    s.tint = 0x101010;
    look.light = true;
    look.c = kLiteLight;
    CHECK(LiteContrast(PlateFillFor(s, look).m.solid, 0x000000) >= 4.5f);
    s.tintStrength = 0;
    CHECK(PlateFillFor(s, look).m.tint == kLiteLight.panel.tint);

    look.transparency = false;
    CHECK(PlateFillFor(s, look).kind == PlateFill::SOLID);
    look.c = kLiteOled;
    s.material = MATERIAL_SOLID;
    CHECK(PlateFillFor(s, look).m.solid == 0);
    look.highContrast = true;   // a contrast theme is never see-through
    s.material = MATERIAL_CLEAR;
    CHECK(PlateFillFor(s, look).kind == PlateFill::SOLID);
}

int wmain()
{
    TestSettings();
    TestIslands();
    TestFills();
    if (g_fail) printf("%d FAILED\n", g_fail);
    else puts("ALL PASSED");
    return g_fail;
}
