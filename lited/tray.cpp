#include "tray.h"
#include <shellapi.h>
#include <shellscalingapi.h>
#include <dwmapi.h>
#include <oleacc.h>
#include <strsafe.h>
#include "appearance.h"
#include "resource_ids.h"

// ---- icon ----

static const UINT kTrayId = 1;
static wchar_t g_tip[128] = L"LiteShell";

// The icon stands on the taskbar, which keeps Windows' own mode when LiteShell is OLED black.
static HICON LoadTrayIcon(bool onLight, int px)
{
    return (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(onLight ? IDI_APP_TRAY_LIGHT : IDI_APP_TRAY_DARK),
                             IMAGE_ICON, px, px, 0);
}

static NOTIFYICONDATAW Icon(HWND hwnd)
{
    NOTIFYICONDATAW nid = { sizeof(nid) };
    nid.hWnd = hwnd;
    nid.uID = kTrayId;
    return nid;
}

void TraySet(HWND hwnd, const wchar_t* tip)
{
    if (tip) StringCchCopyW(g_tip, ARRAYSIZE(g_tip), tip);
    LiteLook look;
    LiteLookLoad(LITE_MODE_SYSTEM, &look);
    HWND bar = FindWindowW(L"Shell_TrayWnd", nullptr);
    const int px = GetSystemMetricsForDpi(SM_CXSMICON, bar ? GetDpiForWindow(bar) : GetDpiForSystem());
    NOTIFYICONDATAW nid = Icon(hwnd);
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_LITESNIP_TRAY;
    nid.hIcon = LoadTrayIcon(look.highContrast ? look.light : LiteWindowsLight(LITE_MODE_SYSTEM), px);
    StringCchCopyW(nid.szTip, ARRAYSIZE(nid.szTip), g_tip);
    if (!Shell_NotifyIconW(NIM_MODIFY, &nid) && Shell_NotifyIconW(NIM_ADD, &nid)) {
        nid.uVersion = NOTIFYICON_VERSION_4;   // keyboard use, and the place of the icon with each message
        Shell_NotifyIconW(NIM_SETVERSION, &nid);
    }
    if (nid.hIcon) DestroyIcon(nid.hIcon);
}

void TraySetTip(HWND hwnd, const wchar_t* tip)
{
    if (!tip) return;
    StringCchCopyW(g_tip, ARRAYSIZE(g_tip), tip);
    NOTIFYICONDATAW nid = Icon(hwnd);
    nid.uFlags = NIF_TIP | NIF_SHOWTIP;
    StringCchCopyW(nid.szTip, ARRAYSIZE(nid.szTip), g_tip);
    if (!Shell_NotifyIconW(NIM_MODIFY, &nid)) TraySet(hwnd, tip);
}

void TrayRemove(HWND hwnd)
{
    NOTIFYICONDATAW nid = Icon(hwnd);
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

void TrayBalloon(HWND hwnd, DWORD flags, const wchar_t* title, const wchar_t* text)
{
    NOTIFYICONDATAW nid = Icon(hwnd);
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = flags | NIIF_RESPECT_QUIET_TIME;
    StringCchCopyW(nid.szInfoTitle, ARRAYSIZE(nid.szInfoTitle), title);
    StringCchCopyW(nid.szInfo, ARRAYSIZE(nid.szInfo), text);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

// ---- menu ----
// Windows runs the menu (keyboard, screen readers, closing); only its picture is ours: a flyout as in
// Windows 11, acrylic with rounded rows. Contrast themes keep Windows' own drawing.

struct MenuRow {
    MSAAMENUINFO name;   // first, where screen readers look for the text of a drawn item
    const TrayItem* item;
};

static LiteLook g_look;
static int g_scale;          // percent of 96 DPI, times Windows' text size
static WNDPROC g_menuProc;
static HFONT g_fText, g_fBold, g_fSmall, g_fIcons;
static HICON g_menuIcon;
static int g_menuIconPx;

static int S(int v) { return MulDiv(v, g_scale, 100); }

struct Picture {             // premultiplied ARGB, so the acrylic behind the menu shows through
    int w, h;
    unsigned* px;
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ old;

    Picture() : w(0), h(0), px(nullptr), dc(nullptr), bitmap(nullptr), old(nullptr) {}
    Picture(int width, int height) : w(0), h(0), px(nullptr), dc(nullptr), bitmap(nullptr), old(nullptr) { Resize(width, height); }
    ~Picture() { Free(); }

    void Free()
    {
        if (dc) {
            if (old) SelectObject(dc, old);
            if (bitmap) DeleteObject(bitmap);
            DeleteDC(dc);
        }
        w = h = 0;
        px = nullptr;
        dc = nullptr;
        bitmap = nullptr;
        old = nullptr;
    }

    bool Resize(int width, int height)
    {
        if (width <= 0 || height <= 0) return false;
        if (dc && width <= w && height <= h) return true;
        Free();
        BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB } };
        dc = CreateCompatibleDC(nullptr);
        if (!dc) return false;
        bitmap = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)&px, nullptr, 0);
        if (!bitmap) { DeleteDC(dc); dc = nullptr; return false; }
        old = SelectObject(dc, bitmap);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        w = width;
        h = height;
        return true;
    }
};

static Picture g_rowBuf, g_maskBuf;

// argb with its alpha times cover (0 to 255), premultiplied (pure integer math)
static unsigned Cover(unsigned argb, unsigned cover)
{
    const unsigned a = ((argb >> 24) * cover + 127) / 255;
    const unsigned r = (((argb >> 16) & 255) * a + 127) / 255;
    const unsigned g = (((argb >> 8) & 255) * a + 127) / 255;
    const unsigned b = ((argb & 255) * a + 127) / 255;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void Blend(unsigned* to, unsigned from)
{
    const unsigned keep = 255 - (from >> 24);
    const unsigned d = *to;
    const unsigned a = (from >> 24) + (((d >> 24) * keep + 127) / 255);
    const unsigned r = ((from >> 16) & 255) + ((((d >> 16) & 255) * keep + 127) / 255);
    const unsigned g = ((from >> 8) & 255) + ((((d >> 8) & 255) * keep + 127) / 255);
    const unsigned b = (from & 255) + (((d & 255) * keep + 127) / 255);
    *to = (a << 24) | (r << 16) | (g << 8) | b;
}

static void Fill(Picture& p, int rw, int rh)
{
    // Windows' acrylic is lighter than a flyout's; most of the flyout color on top gives WinUI's look.
    const unsigned back = Cover((g_look.transparency ? 0xD9000000 : 0xFF000000) | g_look.c.flyout.solid, 255);
    for (int y = 0; p.px && y < rh; y++) {
        unsigned* row = p.px + (size_t)y * p.w;
        for (int x = 0; x < rw; x++) row[x] = back;
    }
}

static void RoundRow(Picture& p, RECT r, float radius, unsigned argb)
{
    if (!p.px || r.left >= r.right || r.top >= r.bottom) return;
    const unsigned full = Cover(argb, 255);
    if (radius <= 0.f) {
        for (int y = r.top; y < r.bottom; y++) {
            unsigned* row = p.px + (size_t)y * p.w;
            for (int x = r.left; x < r.right; x++) Blend(&row[x], full);
        }
        return;
    }
    const float cx = (r.left + r.right) / 2.f, cy = (r.top + r.bottom) / 2.f;
    const float hx = (r.right - r.left) / 2.f - radius, hy = (r.bottom - r.top) / 2.f - radius;
    const int cr = (int)ceilf(radius) + 1;
    for (int y = r.top; y < r.bottom; y++) {
        unsigned* row = p.px + (size_t)y * p.w;
        const bool midY = y >= r.top + cr && y < r.bottom - cr;
        if (midY) {
            for (int x = r.left; x < r.right; x++) Blend(&row[x], full);
            continue;
        }
        const float dy = fmaxf(fabsf(y + .5f - cy) - hy, 0.f);
        for (int x = r.left; x < r.right; x++) {
            if (x >= r.left + cr && x < r.right - cr) {
                Blend(&row[x], full);
                continue;
            }
            const float dx = fmaxf(fabsf(x + .5f - cx) - hx, 0.f);
            const float in = fminf(fmaxf(radius + .5f - sqrtf(dx * dx + dy * dy), 0.f), 1.f);
            if (in > 0.f) Blend(&row[x], Cover(argb, (unsigned)(in * 255.f)));
        }
    }
}

static HFONT MakeFont(const wchar_t* face, int size, int weight)
{
    return CreateFontW(-S(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face);
}

static const wchar_t kText[] = L"Segoe UI Variable Text", kIcons[] = L"Segoe Fluent Icons";

static int MeasureText(const wchar_t* text, HFONT font)
{
    if (!text || !*text || !font) return 0;
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, font);
    RECT box = {};
    DrawTextW(dc, text, -1, &box, DT_VCENTER | DT_SINGLELINE | DT_NOCLIP | DT_CALCRECT);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return box.right;
}

// GDI text has no alpha: drawn white on black in the reusable mask buffer, scanning only r.
static void DrawTextAlpha(Picture& p, int rw, int rh, const wchar_t* text, RECT r, HFONT font, unsigned argb, UINT flags)
{
    if (!text || !*text || !font || !g_maskBuf.Resize(rw, rh)) return;
    int x0 = r.left < 0 ? 0 : r.left, y0 = r.top < 0 ? 0 : r.top;
    int x1 = r.right > rw ? rw : r.right, y1 = r.bottom > rh ? rh : r.bottom;
    if (x0 >= x1 || y0 >= y1) return;
    for (int y = y0; y < y1; y++)
        ZeroMemory(g_maskBuf.px + (size_t)y * g_maskBuf.w + x0, (size_t)(x1 - x0) * sizeof(unsigned));
    HGDIOBJ old = SelectObject(g_maskBuf.dc, font);
    DrawTextW(g_maskBuf.dc, text, -1, &r, flags | DT_VCENTER | DT_SINGLELINE | DT_NOCLIP);
    SelectObject(g_maskBuf.dc, old);
    GdiFlush();
    for (int y = y0; y < y1; y++) {
        const unsigned* m = g_maskBuf.px + (size_t)y * g_maskBuf.w + x0;
        unsigned* d = p.px + (size_t)y * p.w + x0;
        for (int x = x0; x < x1; x++, m++, d++)
            if (const unsigned cover = *m & 255) Blend(d, Cover(argb, cover));
    }
}

void TrayMeasureItem(MEASUREITEMSTRUCT* m)
{
    const MenuRow* row = (const MenuRow*)m->itemData;
    m->itemHeight = row->item->id ? S(34) : S(7);
    m->itemWidth = 0;
    if (!row->item->id) return;
    m->itemWidth = S(12 + 16 + 12) + MeasureText(row->item->text, g_fBold) + S(12);
    if (*row->item->keys) m->itemWidth += S(24) + MeasureText(row->item->keys, g_fSmall);
}

void TrayDrawItem(const DRAWITEMSTRUCT* d)
{
    const MenuRow* row = (const MenuRow*)d->itemData;
    const TrayItem* item = row->item;
    const RECT& at = d->rcItem;
    const int rw = at.right - at.left, rh = at.bottom - at.top;
    if (!g_rowBuf.Resize(rw, rh)) return;
    Fill(g_rowBuf, rw, rh);
    if (!item->id) {
        RoundRow(g_rowBuf, { 0, rh / 2, rw, rh / 2 + S(1) }, 0, g_look.c.divider);
    } else {
        const unsigned color = item->disabled ? g_look.c.textDisabled : g_look.c.text;
        if ((d->itemState & ODS_SELECTED) && !item->disabled)
            RoundRow(g_rowBuf, { S(2), S(1), rw - S(2), rh - S(1) }, (float)S(4), g_look.c.hover);
        const int px = S(16), x = S(12), y = (rh - px) / 2;
        if (item->glyph) {
            const wchar_t glyph[2] = { item->glyph };
            DrawTextAlpha(g_rowBuf, rw, rh, glyph, { x, 0, x + px, rh }, g_fIcons, color, DT_CENTER);
        } else if (g_menuIcon) {
            DrawIconEx(g_rowBuf.dc, x, y, g_menuIcon, g_menuIconPx, g_menuIconPx, 0, nullptr, DI_NORMAL);
            GdiFlush();
        }
        const RECT text = { x + px + S(12), 0, rw - S(12), rh - S(1) };
        const bool isDefault = (d->itemState & ODS_DEFAULT) != 0;
        DrawTextAlpha(g_rowBuf, rw, rh, item->text, text, isDefault ? g_fBold : g_fText, color, d->itemState & ODS_NOACCEL ? DT_HIDEPREFIX : 0);
        if (*item->keys)
            DrawTextAlpha(g_rowBuf, rw, rh, item->keys, text, g_fSmall, item->disabled ? color : g_look.c.text2, DT_RIGHT | DT_NOPREFIX);
    }
    BitBlt(d->hDC, at.left, at.top, rw, rh, g_rowBuf.dc, 0, 0, SRCCOPY);
}

static LRESULT CALLBACK MenuWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        const BOOL dark = !g_look.light;
        const DWM_WINDOW_CORNER_PREFERENCE round = DWMWCP_ROUND;
        const DWM_SYSTEMBACKDROP_TYPE acrylic = DWMSBT_TRANSIENTWINDOW;
        const MARGINS all = { -1, -1, -1, -1 };
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &round, sizeof round);
        if (g_look.transparency) {
            DwmExtendFrameIntoClientArea(hwnd, &all);
            DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &acrylic, sizeof acrylic);
        }
        break;
    }
    case WM_NCPAINT:
    case WM_ERASEBKGND: {
        RECT w, c;
        GetWindowRect(hwnd, &w);
        GetClientRect(hwnd, &c);
        MapWindowPoints(hwnd, nullptr, (POINT*)&c, 2);
        OffsetRect(&c, -w.left, -w.top);
        const bool client = msg == WM_ERASEBKGND;
        HDC dc = client ? (HDC)wp : GetWindowDC(hwnd);
        if (!client) ExcludeClipRect(dc, c.left, c.top, c.right, c.bottom);
        const int ww = w.right - w.left, wh = w.bottom - w.top;
        if (g_rowBuf.Resize(ww, wh)) {
            Fill(g_rowBuf, ww, wh);
            BitBlt(dc, 0, 0, ww, wh, g_rowBuf.dc, 0, 0, SRCCOPY);
        }
        if (!client) ReleaseDC(hwnd, dc);
        return client;
    }
    }
    return CallWindowProcW(g_menuProc, hwnd, msg, wp, lp);
}

// The menu's window belongs to Windows. It is dressed at its creation, before it paints anything.
static LRESULT CALLBACK OnWindowCreated(int code, WPARAM wp, LPARAM lp)
{
    wchar_t cls[8];
    if (code == HCBT_CREATEWND && GetClassNameW((HWND)wp, cls, ARRAYSIZE(cls)) && !lstrcmpW(cls, L"#32768"))
        g_menuProc = (WNDPROC)SetWindowLongPtrW((HWND)wp, GWLP_WNDPROC, (LONG_PTR)MenuWndProc);
    return CallNextHookEx(nullptr, code, wp, lp);
}

int TrayMenu(HWND hwnd, const TrayItem* items, int count, POINT at)
{
    LiteLookLoad(LITE_MODE_SYSTEM, &g_look);
    UINT dpi = 96, dpiY;
    GetDpiForMonitor(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &dpi, &dpiY);
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
    g_scale = MulDiv(-ncm.lfMenuFont.lfHeight, 100, 12);   // 12 at 96 DPI and 100% text size
    if (g_scale < 100) g_scale = MulDiv(dpi, 100, 96);

    if (!g_look.highContrast) {
        g_fText = MakeFont(kText, 14, FW_NORMAL);
        g_fBold = MakeFont(kText, 14, FW_SEMIBOLD);
        g_fSmall = MakeFont(kText, 12, FW_NORMAL);
        g_fIcons = MakeFont(kIcons, 16, FW_NORMAL);
        g_menuIconPx = S(16);
        g_menuIcon = LoadTrayIcon(g_look.light, g_menuIconPx);
    }

    HMENU menu = CreatePopupMenu();
    MenuRow rows[8] = {};
    wchar_t text[8][96], name[8][64];
    for (int i = 0; menu && i < count && i < ARRAYSIZE(rows); i++) {
        const TrayItem& it = items[i];
        StringCchPrintfW(text[i], ARRAYSIZE(text[i]), *it.keys ? L"%s\t%s" : L"%s", it.text, it.keys);
        int n = 0;
        for (const wchar_t* c = it.text; *c && n < ARRAYSIZE(name[i]) - 1; c++)
            if (*c != L'&') name[i][n++] = *c;
        name[i][n] = 0;
        rows[i] = { { (DWORD)MSAA_MENU_SIG, (DWORD)n, name[i] }, &it };
        MENUITEMINFOW mi = { sizeof(mi), MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_DATA | MIIM_STRING };
        mi.fType = (g_look.highContrast ? 0 : MFT_OWNERDRAW) | (it.id ? 0 : MFT_SEPARATOR);
        mi.fState = (it.disabled ? MFS_DISABLED : 0) | (i ? 0 : MFS_DEFAULT);
        mi.wID = it.id;
        mi.dwItemData = (ULONG_PTR)&rows[i];
        mi.dwTypeData = text[i];
        InsertMenuItemW(menu, i, TRUE, &mi);
    }
    HHOOK created = g_look.highContrast ? nullptr : SetWindowsHookExW(WH_CBT, OnWindowCreated, nullptr, GetCurrentThreadId());
    SetForegroundWindow(hwnd);   // so the menu closes when the user clicks elsewhere
    const int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_NOANIMATION, at.x, at.y, 0, hwnd, nullptr);
    if (created) UnhookWindowsHookEx(created);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (g_fText) { DeleteObject(g_fText); g_fText = nullptr; }
    if (g_fBold) { DeleteObject(g_fBold); g_fBold = nullptr; }
    if (g_fSmall) { DeleteObject(g_fSmall); g_fSmall = nullptr; }
    if (g_fIcons) { DeleteObject(g_fIcons); g_fIcons = nullptr; }
    if (g_menuIcon) { DestroyIcon(g_menuIcon); g_menuIcon = nullptr; }
    g_rowBuf.Free();
    g_maskBuf.Free();
    return cmd;
}
