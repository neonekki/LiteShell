#include "app/theme.h"
#include <math.h>
#include <shlobj.h>
#include "common/settings.h"
#include "ini.h"

static DWORD ReadRegDword(const wchar_t* subkey, const wchar_t* value, DWORD fallback)
{
    DWORD v = fallback, size = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, subkey, value, RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS)
        return fallback;
    return v;
}

static bool WindowsAppDark()
{
    return ReadRegDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"AppsUseLightTheme", 1) == 0;
}

static bool WindowsSystemDark()
{
    return ReadRegDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"SystemUsesLightTheme", 0) == 0;
}

static DWORD MixRgb(DWORD a, DWORD b, float t)
{
    auto ch = [&](int s) -> DWORD {
        float va = (float)((a >> s) & 0xFF), vb = (float)((b >> s) & 0xFF);
        int v = (int)(va + (vb - va) * t + 0.5f);
        return (DWORD)(v < 0 ? 0 : v > 255 ? 255 : v);
    };
    return (ch(16) << 16) | (ch(8) << 8) | ch(0);
}

static float Lum(DWORD rgb)
{
    auto ch = [&](int s) {
        float c = ((rgb >> s) & 0xFF) / 255.0f;
        return c <= 0.03928f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * ch(16) + 0.7152f * ch(8) + 0.0722f * ch(0);
}

static float ContrastRatio(DWORD a, DWORD b)
{
    float la = Lum(a), lb = Lum(b);
    return la > lb ? (la + 0.05f) / (lb + 0.05f) : (lb + 0.05f) / (la + 0.05f);
}

static DWORD PickOnColor(DWORD bg)
{
    return ContrastRatio(bg, 0x000000) > ContrastRatio(bg, 0xFFFFFF) ? 0x000000 : 0xFFFFFF;
}

// Ensures accent stays readable on a light surface (mirrors LiteStart's Readable()).
static DWORD ReadableOnLight(DWORD c)
{
    for (int i = 0; i < 12 && ContrastRatio(c, 0xFFFFFF) < 3.6f; i++)
        c = MixRgb(c, 0x000000, 0.14f);
    return c;
}

// Reads Windows' accent color from DWM (ABGR DWORD) and tunes brightness to match Windows 11.
static DWORD WindowsAccent(bool dark)
{
    DWORD abgr = ReadRegDword(L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", 0);
    if (!abgr) return dark ? 0x60CDFF : 0x005FB8;
    DWORD rgb = ((abgr & 0xFF) << 16) | (abgr & 0xFF00) | ((abgr >> 16) & 0xFF);
    if (dark) {
        for (int i = 0; i < 10 && ContrastRatio(rgb, 0x1A1A1A) < 5.0f; i++)
            rgb = MixRgb(rgb, 0xFFFFFF, 0.16f);
        return rgb;
    }
    return ReadableOnLight(rgb);
}

struct StartLook {
    bool found;
    int theme;        // 0 black, 1 gray, 2 light, 3 custom, 4 windows
    DWORD accent;     // 0xRRGGBB
    bool winAccent;
    DWORD custom;     // 0xRRGGBB
};

static StartLook ReadLiteStartLook()
{
    StartLook l = { false, 0, 0x3DC4FF, false, 0x808080 };
    wchar_t appData[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) return l;
    wchar_t path[MAX_PATH];
    if (lstrlenW(appData) + 26 >= MAX_PATH) return l;
    wsprintfW(path, L"%s\\LiteStart\\settings.ini", appData);

    IniDoc doc;
    IniInit(&doc);
    if (IniLoadFile(&doc, path) == INI_OK) {
        l.found = true;
        wchar_t val[64];
        if (IniGet(&doc, L"look", L"theme", val, ARRAYSIZE(val))) {
            if (!lstrcmpiW(val, L"black")) l.theme = 0;
            else if (!lstrcmpiW(val, L"gray")) l.theme = 1;
            else if (!lstrcmpiW(val, L"light")) l.theme = 2;
            else if (!lstrcmpiW(val, L"custom")) l.theme = 3;
            else if (!lstrcmpiW(val, L"windows")) l.theme = 4;
        }
        DWORD parsed = 0;
        if (IniGet(&doc, L"look", L"accent", val, ARRAYSIZE(val)) && ParseHexColor(val, &parsed))
            l.accent = parsed & 0xFFFFFF;
        if (IniGet(&doc, L"look", L"use_windows_accent", val, ARRAYSIZE(val)))
            l.winAccent = !lstrcmpiW(val, L"true") || !lstrcmpiW(val, L"1") || !lstrcmpiW(val, L"yes");
        if (IniGet(&doc, L"look", L"custom_color", val, ARRAYSIZE(val)) && ParseHexColor(val, &parsed))
            l.custom = parsed & 0xFFFFFF;
    }
    IniFree(&doc);
    return l;
}

void LiteThemeLoad(int snipTheme, LitePalette* out)
{
    StartLook st = ReadLiteStartLook();
    int effective = 0;   // 0 black, 1 gray, 2 light, 3 custom

    if (snipTheme == THEME_LIGHT) {
        effective = 2;
    } else if (snipTheme == THEME_DARK) {
        effective = (st.found && (st.theme == 0 || st.theme == 1 || st.theme == 3)) ? st.theme : 1;
    } else {
        // THEME_SYSTEM: mirror LiteStart's look when present, else match Windows mode.
        if (st.found) {
            effective = st.theme == 4 ? (WindowsSystemDark() ? 1 : 2) : st.theme;
        } else {
            effective = WindowsAppDark() ? 1 : 2;
        }
    }

    bool dark = effective != 2;
    out->dark = dark;
    if (effective == 0) {
        // LiteStart Black
        out->surface = 0x050507;
        out->frostAlpha = 160;
        out->solidBack = 0x101012;
        out->pop = 0x141416;
        out->stroke = 0xFFFFFF;
        out->strokeAlpha = 32;
        out->sheen = 0xFFFFFF;
        out->sheenAlpha = 26;
        out->divider = 0xFFFFFF;
        out->dividerAlpha = 30;
        out->hover = 0xFFFFFF;
        out->hoverAlpha = 28;
        out->text = 0xFFFFFF;
        out->sub = 0xC5C5C5;
        out->tipBack = 0x121214;
        out->tipAlpha = 228;
        out->shadowAlpha = 120;
    } else if (effective == 3) {
        // LiteStart Custom tinted dark surface
        DWORD c = st.custom & 0xFFFFFF;
        out->surface = MixRgb(c, 0x0C0C0C, 0.90f);
        out->frostAlpha = 158;
        out->solidBack = MixRgb(c, 0x141414, 0.86f);
        out->pop = MixRgb(c, 0x161616, 0.88f);
        out->stroke = 0xFFFFFF;
        out->strokeAlpha = 34;
        out->sheen = 0xFFFFFF;
        out->sheenAlpha = 28;
        out->divider = 0xFFFFFF;
        out->dividerAlpha = 32;
        out->hover = 0xFFFFFF;
        out->hoverAlpha = 28;
        out->text = 0xFFFFFF;
        out->sub = MixRgb(c, 0xFFFFFF, 0.86f);
        out->tipBack = out->pop;
        out->tipAlpha = 230;
        out->shadowAlpha = 115;
    } else if (effective == 1) {
        // LiteStart Gray (Windows 11 Acrylic dark)
        out->surface = 0x1A1A1A;
        out->frostAlpha = 148;
        out->solidBack = 0x202022;
        out->pop = 0x232325;
        out->stroke = 0xFFFFFF;
        out->strokeAlpha = 34;
        out->sheen = 0xFFFFFF;
        out->sheenAlpha = 26;
        out->divider = 0xFFFFFF;
        out->dividerAlpha = 32;
        out->hover = 0xFFFFFF;
        out->hoverAlpha = 28;
        out->text = 0xFFFFFF;
        out->sub = 0xC5C5C5;
        out->tipBack = 0x1F1F22;
        out->tipAlpha = 228;
        out->shadowAlpha = 110;
    } else {
        // LiteStart Light
        out->surface = 0xF3F3F3;
        out->frostAlpha = 214;
        out->solidBack = 0xF6F6F7;
        out->pop = 0xF9F9FA;
        out->stroke = 0x000000;
        out->strokeAlpha = 24;
        out->sheen = 0xFFFFFF;
        out->sheenAlpha = 140;
        out->divider = 0x000000;
        out->dividerAlpha = 24;
        out->hover = 0x808080;
        out->hoverAlpha = 42;
        out->text = 0x1B1B1B;
        out->sub = 0x575757;
        out->tipBack = 0xF8F8F9;
        out->tipAlpha = 238;
        out->shadowAlpha = 56;
    }

    // Accent: exact LiteStart rule.
    if (st.winAccent) {
        out->accent = WindowsAccent(dark);
    } else if (dark) {
        out->accent = st.accent;
    } else {
        out->accent = (st.accent == 0x3DC4FF) ? 0x0067C0 : ReadableOnLight(st.accent);
    }
    out->onAccent = PickOnColor(out->accent);

    // Semantic Finish (LiteStart Mint / emerald) & Cancel hover tint.
    out->confirm = dark ? 0x4FE0B0 : 0x16A34A;
    out->onConfirm = PickOnColor(out->confirm);
    out->danger = dark ? 0xF87171 : 0xDC2626;
}

static int CALLBACK CheckFontProc(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lp)
{
    *(bool*)lp = true;
    return 0;
}

const wchar_t* LiteUiFontName()
{
    static int cached = -1;
    if (cached < 0) {
        bool found = false;
        HDC dc = GetDC(nullptr);
        if (dc) {
            LOGFONTW lf = {};
            lf.lfCharSet = DEFAULT_CHARSET;
            lstrcpyW(lf.lfFaceName, L"Segoe UI Variable Text");
            EnumFontFamiliesExW(dc, &lf, CheckFontProc, (LPARAM)&found, 0);
            ReleaseDC(nullptr, dc);
        }
        cached = found ? 1 : 0;
    }
    return cached ? L"Segoe UI Variable Text" : L"Segoe UI";
}

HFONT LiteUiFont(UINT dpi, int px, int weight)
{
    int h = -MulDiv(px, (int)(dpi ? dpi : 96), 96);
    return CreateFontW(h, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, LiteUiFontName());
}
