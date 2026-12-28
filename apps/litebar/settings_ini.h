// LiteBar's settings in %APPDATA%\LiteBar\settings.ini, read by TaskbarLite.exe and TaskbarLiteTap.dll.
// The Hub writes the file; settings.schema.json lists every key. A missing or invalid value keeps its default,
// and every default means "Windows' own look, write nothing".
#pragma once
#include "ini_values.h"

enum BarMaterial { MATERIAL_WINDOWS, MATERIAL_ACRYLIC, MATERIAL_CLEAR, MATERIAL_TINTED, MATERIAL_SOLID };
enum BarShape { SHAPE_WINDOWS, SHAPE_FLOATING, SHAPE_ISLANDS };
enum BarIndicator { INDICATOR_WINDOWS, INDICATOR_WIDE, INDICATOR_DOT };
enum BarPreview { PREVIEW_WINDOWS, PREVIEW_CLEAR, PREVIEW_COLOR };

struct BarSettings {
    bool enabled = true;             // [general] enabled, which Lited owns
    int material = MATERIAL_WINDOWS;
    bool tintAccent = true;          // tint=accent
    unsigned tint = 0;               // 0xRRGGBB, when tintAccent is false
    int tintStrength = 40;           // percent
    int shape = SHAPE_WINDOWS;
    int indicator = INDICATOR_WINDOWS;
    bool timeOnly = false, semibold = false;
    int preview = PREVIEW_WINDOWS;
    unsigned previewColor = 0;       // 0xRRGGBB
    int previewOpacity = 100;        // percent

    bool OwnBar() const { return material != MATERIAL_WINDOWS || shape != SHAPE_WINDOWS; }
    bool WindowsLook() const { return !OwnBar() && indicator == INDICATOR_WINDOWS && !timeOnly && !semibold && preview == PREVIEW_WINDOWS; }
};

inline BarSettings BarSettingsFrom(const IniDoc* d)
{
    static const wchar_t* const materials[] = { L"windows", L"acrylic", L"clear", L"tinted", L"solid" };
    static const wchar_t* const shapes[] = { L"windows", L"floating", L"islands" };
    static const wchar_t* const indicators[] = { L"windows", L"wide", L"dot" };
    static const wchar_t* const previews[] = { L"windows", L"clear", L"color" };
    BarSettings s;
    IniGetBool(d, L"general", L"enabled", &s.enabled);
    IniGetChoice(d, L"bar", L"material", materials, 5, &s.material);
    s.tintAccent = !IniGetColor(d, L"bar", L"tint", &s.tint);
    IniGetInt(d, L"bar", L"tint_strength", 0, 100, &s.tintStrength);
    IniGetChoice(d, L"bar", L"shape", shapes, 3, &s.shape);
    IniGetChoice(d, L"apps", L"indicator", indicators, 3, &s.indicator);
    IniGetBool(d, L"clock", L"time_only", &s.timeOnly);
    IniGetBool(d, L"clock", L"semibold", &s.semibold);
    IniGetChoice(d, L"preview", L"mode", previews, 3, &s.preview);
    IniGetColor(d, L"preview", L"color", &s.previewColor);
    IniGetInt(d, L"preview", L"opacity", 0, 100, &s.previewOpacity);
    return s;
}

inline bool BarSettingsFile(wchar_t* out, DWORD cch)
{
    const DWORD n = ExpandEnvironmentStringsW(L"%APPDATA%\\LiteBar\\settings.ini", out, cch);
    return n && n <= cch && out[0] != L'%';
}

inline BarSettings BarSettingsLoad()
{
    wchar_t path[MAX_PATH];
    IniDoc d;
    IniInit(&d);
    if (BarSettingsFile(path, MAX_PATH)) IniLoadFile(&d, path);   // missing or unreadable: defaults
    const BarSettings s = BarSettingsFrom(&d);
    IniFree(&d);
    return s;
}