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

static int S(int v) { return MulDiv(v, g_scale, 100); }

struct Picture {             // premultiplied ARGB, so the acrylic behind the menu shows through
    int w, h;
    unsigned* px;
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ old;

    Picture(int width, int height) : w(width), h(height), px(nullptr)
    {
        BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB } };
        dc = CreateCompatibleDC(nullptr);
        bitmap = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)&px, nullptr, 0);
        old = SelectObject(dc, bitmap);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
    }
    ~Picture()
    {
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }
};

// argb with its alpha times cover (0 to 255), premultiplied
static unsigned Cover(unsigned argb, unsigned cover)
{
    const unsigned a = (argb >> 24) * cover / 255;
    return a << 24 | LiteMix(0, argb & 0xFFFFFF, a / 255.f);
}

static void Blend(unsigned* to, unsigned from)
{
    const unsigned keep = 255 - (from >> 24);
    unsigned out = 0;
    for (int s = 0; s < 32; s += 8) out |= (((from >> s) & 255) + ((*to >> s) & 255) * keep / 255) << s;
    *to = out;
}

static void Fill(Picture& p)
{
    // Windows' acrylic is lighter than a flyout's; most of the flyout color on top gives WinUI's look.
    const unsigned back = Cover((g_look.transparency ? 0xD9000000 : 0xFF000000) | g_look.c.flyout.solid, 255);
    for (int i = 0; p.px && i < p.w * p.h; i++) p.px[i] = back;
}

static void RoundRow(Picture& p, RECT r, float radius, unsigned argb)
{
    const float cx = (r.left + r.right) / 2.f, cy = (r.top + r.bottom) / 2.f;
    const float hx = (r.right - r.left) / 2.f - radius, hy = (r.bottom - r.top) / 2.f - radius;
    for (int y = r.top; p.px && y < r.bottom; y++)
        for (int x = r.left; x < r.right; x++) {
            const float dx = fmaxf(fabsf(x + .5f - cx) - hx, 0), dy = fmaxf(fabsf(y + .5f - cy) - hy, 0);
            const float in = fminf(fmaxf(radius + .5f - sqrtf(dx * dx + dy * dy), 0), 1);
            Blend(&p.px[y * p.w + x], Cover(argb, (unsigned)(in * 255)));
        }
}

static HFONT Font(const wchar_t* face, int size, int weight)
{
    return CreateFontW(-S(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face);
}

// GDI text has no alpha: drawn white on black, its brightness is the coverage. p null: only measures. Returns the width.
static int Text(Picture* p, const wchar_t* text, RECT r, const wchar_t* face, int size, int weight, unsigned argb, UINT flags)
{
    Picture mask(p ? p->w : 1, p ? p->h : 1);
    HFONT font = Font(face, size, weight);
    HGDIOBJ old = SelectObject(mask.dc, font);
    flags |= DT_VCENTER | DT_SINGLELINE | DT_NOCLIP;
    RECT box = {};
    DrawTextW(mask.dc, text, -1, &box, flags | DT_CALCRECT);
    if (p) {
        DrawTextW(mask.dc, text, -1, &r, flags);
        GdiFlush();
        for (int i = 0; p->px && mask.px && i < p->w * p->h; i++)
            if (const unsigned cover = mask.px[i] & 255) Blend(&p->px[i], Cover(argb, cover));
    }
    SelectObject(mask.dc, old);
    DeleteObject(font);
    return box.right;
}

static const wchar_t kText[] = L"Segoe UI Variable Text", kIcons[] = L"Segoe Fluent Icons";

void TrayMeasureItem(MEASUREITEMSTRUCT* m)
{
    const MenuRow* row = (const MenuRow*)m->itemData;
    m->itemHeight = row->item->id ? S(34) : S(7);
    m->itemWidth = 0;
    if (!row->item->id) return;
    m->itemWidth = S(12 + 16 + 12) + Text(nullptr, row->item->text, {}, kText, 14, FW_SEMIBOLD, 0, 0) + S(12);
    if (*row->item->keys) m->itemWidth += S(24) + Text(nullptr, row->item->keys, {}, kText, 12, FW_NORMAL, 0, 0);
}

void TrayDrawItem(const DRAWITEMSTRUCT* d)
{
    const MenuRow* row = (const MenuRow*)d->itemData;
    const TrayItem* item = row->item;
    const RECT& at = d->rcItem;
    Picture p(at.right - at.left, at.bottom - at.top);
    Fill(p);
    if (!item->id) {
        RoundRow(p, { 0, p.h / 2, p.w, p.h / 2 + S(1) }, 0, g_look.c.divider);
    } else {
        const unsigned color = item->disabled ? g_look.c.textDisabled : g_look.c.text;
        if ((d->itemState & ODS_SELECTED) && !item->disabled)
            RoundRow(p, { S(2), S(1), p.w - S(2), p.h - S(1) }, (float)S(4), g_look.c.hover);
        const int px = S(16), x = S(12), y = (p.h - px) / 2;
        if (item->glyph) {
            const wchar_t glyph[2] = { item->glyph };
            Text(&p, glyph, { x, 0, x + px, p.h }, kIcons, 16, FW_NORMAL, color, DT_CENTER);
        } else if (HICON icon = LoadTrayIcon(g_look.light, px)) {
            DrawIconEx(p.dc, x, y, icon, px, px, 0, nullptr, DI_NORMAL);
            GdiFlush();
            DestroyIcon(icon);
        }
        const RECT text = { x + px + S(12), 0, p.w - S(12), p.h - S(1) };
        const bool isDefault = (d->itemState & ODS_DEFAULT) != 0;
        Text(&p, item->text, text, kText, 14, isDefault ? FW_SEMIBOLD : FW_NORMAL, color, d->itemState & ODS_NOACCEL ? DT_HIDEPREFIX : 0);
        Text(&p, item->keys, text, kText, 12, FW_NORMAL, item->disabled ? color : g_look.c.text2, DT_RIGHT | DT_NOPREFIX);
    }
    BitBlt(d->hDC, at.left, at.top, p.w, p.h, p.dc, 0, 0, SRCCOPY);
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
        Picture p(w.right - w.left, w.bottom - w.top);
        Fill(p);
        BitBlt(dc, 0, 0, p.w, p.h, p.dc, 0, 0, SRCCOPY);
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
    return cmd;
}
