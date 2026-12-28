// What the taskbar should look like: plain rules without XAML, so tests/settings_test.cpp can prove them outside explorer.
#pragma once
#include <algorithm>
#include <vector>
#include "appearance.h"
#include "settings_ini.h"

struct Span { float left, right; };

constexpr float kPlateSide = 8, kPlateTop = 4;   // the gap around a floating bar; its corners are 8 too

// Split islands. items: every button and the tray in any order, from the bar's left edge. A gap over 24 starts a new plate.
inline std::vector<Span> Islands(std::vector<Span> items, float width)
{
    std::sort(items.begin(), items.end(), [](Span a, Span b) { return a.left < b.left; });
    std::vector<Span> out;
    for (const Span& s : items) {
        if (s.right - s.left < 1 || s.right <= 0 || s.left >= width) continue;   // hidden, or parked off screen for reuse
        if (!out.empty() && s.left - out.back().right <= 24) out.back().right = max(out.back().right, s.right);
        else out.push_back(s);
    }
    for (Span& s : out) s = { max(kPlateSide, s.left - 2), min(width - kPlateSide, s.right + 2) };
    return out;
}

inline bool SameSpans(const std::vector<Span>& a, const std::vector<Span>& b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](Span x, Span y) { return fabsf(x.left - y.left) <= .5f && fabsf(x.right - y.right) <= .5f; });
}

struct PlateFill {
    enum Kind { NONE, ACRYLIC, SOLID } kind;
    LiteMaterial m;          // SOLID uses m.solid
};

inline PlateFill PlateFillFor(const BarSettings& s, const LiteLook& look)
{
    PlateFill f = { PlateFill::ACRYLIC, look.c.panel };
    if (look.highContrast) return { PlateFill::SOLID, f.m };
    if (s.material == MATERIAL_CLEAR) return { PlateFill::NONE, f.m };
    if (s.material == MATERIAL_TINTED) {
        // Icons and text stay as Windows draws them, so the tint gives way until they read on it.
        const unsigned tint = LiteReadable(s.tintAccent ? look.accent : s.tint, look.light ? 0x000000 : 0xFFFFFF, !look.light);
        const float t = s.tintStrength / 100.f;
        f.m.tint = LiteMix(f.m.tint, tint, t);
        f.m.solid = LiteMix(f.m.solid, tint, t);
        f.m.tintOpacity += (.8f - f.m.tintOpacity) * t;   // .8 and .8: Windows' own accent acrylic
        f.m.luminosity += (.8f - f.m.luminosity) * t;
    }
    if (s.material == MATERIAL_SOLID || !look.transparency) f.kind = PlateFill::SOLID;
    return f;
}