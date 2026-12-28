// Shared LiteStart-aligned visual tokens for LiteSnip's overlay, mode bar, toolbar,
// popovers, tooltips, and confirmation toast.
// Colors are 0xRRGGBB (Canvas byte order). Convert with RgbToColorref() for GDI.
#pragma once
#include <windows.h>

struct LitePalette {
    bool dark;
    DWORD surface;      // translucent panel tint over blurred screen
    int frostAlpha;     // tint opacity 0..255 on frosted panels
    DWORD solidBack;    // opaque panel background when bar_style=solid
    DWORD pop;          // elevated card/toast surface
    DWORD stroke;       // outer hairline rim RGB
    int strokeAlpha;    // outer rim opacity 0..255
    DWORD sheen;        // subtle inner top-edge highlight RGB
    int sheenAlpha;     // inner highlight opacity 0..255
    DWORD divider;      // subtle group divider RGB
    int dividerAlpha;   // divider opacity 0..255
    DWORD hover;        // hover pill RGB
    int hoverAlpha;     // hover pill opacity 0..255
    DWORD text;         // primary ink
    DWORD sub;          // secondary ink
    DWORD accent;       // active selection / tool pill / selection frame
    DWORD onAccent;     // contrast-safe ink on accent
    DWORD confirm;      // Finish button (LiteStart mint/green harmonized)
    DWORD onConfirm;    // contrast-safe ink on confirm
    DWORD danger;       // Cancel hover tint
    DWORD tipBack;      // tooltip panel fill
    int tipAlpha;       // tooltip fill opacity
    int shadowAlpha;    // soft outer drop shadow peak alpha
};

// Loads the active palette using LiteSnip's [ui] theme override and, when present,
// LiteStart's %APPDATA%\LiteStart\settings.ini ([look] theme, accent, use_windows_accent, custom_color).
void LiteThemeLoad(int snipTheme, LitePalette* out);

// Preferred UI typeface: "Segoe UI Variable Text" on Windows 11, falling back to "Segoe UI".
const wchar_t* LiteUiFontName();

// Creates a crisp UI font at logical size px scaled to dpi.
HFONT LiteUiFont(UINT dpi, int px, int weight = FW_NORMAL);
