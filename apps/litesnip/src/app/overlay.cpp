#include "app/overlay.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <oleacc.h>
#include <imm.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <initializer_list>
#include "app/access.h"
#include "app/saveas.h"
#include "app/toolbar.h"
#include "common/log.h"
#include "common/protocol.h"
#include "tools/doc.h"
#include "tools/effect.h"
#include "tools/render.h"
#include "tools/textedit.h"

// Input handlers only change the state in g. After each batch of input, Tick works out what has to be on the screen
// (Targets), moves every fade and glide on (Animate), and invalidates what differs from the picture that is there
// (Refresh). Paint then composes the invalid rectangles on the CPU, in bands of kBand rows in one shared buffer: the
// frame dimmed, the highlighted rectangle as it was, the annotations, the selection frame, the finished pictures of the
// bars. No second full-size bitmap exists, and no GPU stack is loaded: Direct2D cost about 140 ms and over 100 MB.
//
// Annotations are vectors in virtual-screen pixels, independent of the selection. They are
// shown and exported clipped to the selection, so resizing the selection is the crop.

struct OverlayWindow {
    HWND hwnd;
    const MonitorFrame* frame;
    bool shown;
    float fade;           // 0..1: the dimmed picture over the live screen
    HCURSOR cross;
};

struct View {             // the selection, or what a click would select, as it is on the screen
    bool shown, grips;
    RECT rc;
    float grip;           // 0..1: how far the corner grips have grown
};

enum { GRAB_NONE = 0, GRAB_HANDLE, GRAB_DRAW, GRAB_MOVE, GRAB_SHAPE_HANDLE, GRAB_SELECTION, GRAB_TEXT, GRAB_ITEM };
enum { ON_NONE = 0, ON_CAPTURE, ON_EDIT, ON_FLYOUT };   // the panels that take input, the topmost last

struct OverlayState {
    const MonitorFrame* frames;
    int count;
    const WindowItem* windows;
    int windowCount;
    const Settings* s;
    OverlayWindow win[kMaxMonitors];
    RECT bounds;          // union of all monitors
    HANDLE others;        // signaled when the other monitors' pictures are there, null after that
    OverlayExportFn exportNow;
    void* exportCtx;
    bool exporting;       // exportNow is running (a dialog may be up); input is ignored
    HWND prevForeground;  // the window that had the foreground before the capture
    OverlayAction action;
    bool done;
    bool ready;           // the first picture is on the screen: the bars may come
    double now;           // ms since the start

    int mode;             // MODE_REGION, MODE_WINDOW or MODE_FULLSCREEN
    POINT cursor;         // last known cursor position
    int pick;             // Window mode: the window chosen with the arrow keys, else -1
    bool pressed;         // left button down outside the bars
    bool dragging;        // the press moved past kDragThreshold: region drag
    bool hasSel;
    POINT anchor;         // where the press started
    POINT corner;         // the moving corner
    RECT sel;             // virtual-screen pixels, right and bottom exclusive

    // Annotation.
    Doc doc;
    int tool;             // TOOL_*
    int colorIndex;       // palette index, or paletteCount for the custom color
    DWORD customColor;    // 0xRRGGBB
    int widthPx;          // stroke thickness at 100% scaling
    TextStyle text;       // what new text gets
    Shape live;           // shape being drawn or typed, valid while liveActive
    bool liveActive;
    TextEdit typed;       // the text taking typed characters: live, or a placed one
    int typedIndex;       // that placed text, -1 for a new one
    int picked;           // shape chosen with the Select tool, -1 if none
    Shape before;         // the picked or edited shape as it was before a drag or an edit started
    int grab;             // GRAB_*: what the left button is doing, besides the selection drag
    int handle;           // selection handle 0..7, or the shape handle
    RECT fixedSel;        // the selection when a drag of it started
    POINT grabDelta;      // press point minus the handle point, so a still handle changes nothing
    POINT last;           // last point of a move
    bool record;          // before holds the picked shape from before a slider drag
    RECT dirty;           // annotation area to repaint
    bool caretOn;
    double caretDue;      // when the caret blinks next

    // Bars.
    Panel capture, bar, tip, label;
    Flyout fly;
    bool flyNew;          // opened, or scrolled: lay it out again
    bool flyDown;         // it opens downward
    UiState ui;           // what the bars were laid out for
    RECT barSel;          // the selection the edit bar was placed for
    int side;             // BarBox: where the edit bar is
    int hotOn, hotId;     // item under the pointer
    int downOn, downId;   // item the left button went down on
    int focusOn, focusId; // item with the keyboard focus
    int tipOn, tipId;     // item the tooltip belongs to, or will
    double tipDue;        // when it shows, 0 for never
    float pillFrom, pillTo, pillT;
    double copiedUntil;   // the Copy button says "Copied" until then
    int wheel;            // wheel movement below one notch
    wchar_t typeAhead[LF_FACESIZE];   // letters typed into an open font or size list
    int typeLen;
    double typeTime;      // of the last letter; a pause of 1 s starts over
    bool ateKey;          // OnKey used the key: no character follows

    // On the screen.
    View view;
    RECT glideFrom, glideTo;   // the highlight on its way from window to window
    float glideT, grip;
    RECT seenSel;         // the selection the blurs were painted for
    const MonitorFrame* scene;   // the monitor PanelDraw works on

    // Paint resources.
    HDC bandDC;
    HBITMAP bandBmp;
    HGDIOBJ bandOld;
    DWORD* band;
    int bandW;
    BYTE* mask;           // canvas coverage scratch, one band
    int dim;              // brightness outside the selection, 256 is full

    // Paint cost after the first frame, for the debug log.
    int paints;
    long long paintTicks, paintMaxTicks;
    int dragPaints;
    double dragStart, dragLast, dragGap;
};
static OverlayState g;

static const wchar_t kClass[] = L"LiteSnipOverlay";
static const int kDragThreshold = 3;   // pixels of movement before a press becomes a drag
static const int kBand = 64;           // rows per compose band
static const float kFade = 83, kMove = 167;   // ms

// The frozen screen for the blur tool: the frames, limited to the selection.
class FramesSource : public PixelSource {
public:
    void Read(const RECT& r, DWORD* out) const override
    {
        int w = r.right - r.left;
        ZeroMemory(out, (SIZE_T)w * (r.bottom - r.top) * sizeof(DWORD));
        for (int i = 0; i < g.count; i++) {
            const MonitorFrame& f = g.frames[i];
            RECT part;
            if (!f.img.px || !IntersectRect(&part, &r, &f.rc)) continue;
            for (int y = part.top; y < part.bottom; y++)
                CopyMemory(out + (SIZE_T)(y - r.top) * w + (part.left - r.left),
                           f.img.px + (SIZE_T)(y - f.rc.top) * f.img.w + (part.left - f.rc.left),
                           (SIZE_T)(part.right - part.left) * sizeof(DWORD));
        }
    }
    RECT Bounds() const override { return g.sel; }
};
static FramesSource g_source;

static int Px(int px, UINT dpi) { return MulDiv(px, (int)dpi, 96); }
static int Limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static bool Down(int vk) { return GetKeyState(vk) < 0; }

static int MonitorIndexAt(POINT p)
{
    for (int i = 0; i < g.count; i++)
        if (PtInRect(&g.frames[i].rc, p)) return i;
    return -1;
}

static UINT DpiAt(POINT p)
{
    int mi = MonitorIndexAt(p);
    return mi < 0 ? 96 : g.frames[mi].dpi;
}

// ---- what is where ----

static Panel* PanelOf(int on)
{
    return on == ON_CAPTURE ? &g.capture : on == ON_EDIT ? &g.bar : on == ON_FLYOUT ? &g.fly.p : nullptr;
}

// The panel under p, and its item there or null.
static int BarAt(POINT p, const Item** it)
{
    *it = nullptr;
    for (int on = ON_FLYOUT; on > ON_NONE; on--) {
        const Panel* q = PanelOf(on);
        if (!q->up || !PtInRect(&q->box, p)) continue;
        *it = PanelHit(q, p);
        return on;
    }
    return ON_NONE;
}

static const Item* Focused()
{
    return g.focusId ? PanelFind(PanelOf(g.focusOn), g.focusId) : nullptr;
}

static bool ListOpen()
{
    return g.fly.p.up && (g.fly.kind == FLY_FONTS || g.fly.kind == FLY_SIZES);
}

// The rectangle a click in Full screen mode would select: the monitor under p, or all.
static RECT FullscreenTarget(POINT p)
{
    if (g.s->fullscreenDefaultTarget == FS_ALL) return g.bounds;
    int i = MonitorIndexAt(p);
    return g.frames[i < 0 ? 0 : i].rc;
}

// The rectangle shown undimmed: the selection, or what a click would select now.
static bool Highlight(RECT* r)
{
    if (g.dragging || g.hasSel) {
        *r = g.sel;
        return !IsRectEmpty(r);
    }
    const Item* it;
    if (g.fly.p.up || (g.pick < 0 && BarAt(g.cursor, &it))) return false;
    if (g.mode == MODE_WINDOW) {
        int i = g.pick >= 0 ? g.pick : WindowsHitTest(g.windows, g.windowCount, g.cursor);
        if (i < 0) return false;
        *r = g.windows[i].rc;
        return true;
    }
    if (g.mode == MODE_FULLSCREEN) {
        *r = FullscreenTarget(g.cursor);
        return true;
    }
    return false;
}

// A finished selection: the edit bar, the handles and annotation apply.
static bool Finished()
{
    return g.hasSel && !g.dragging;
}

// The 8 selection handles: corners and edge midpoints, clockwise from the top left.
static POINT HandlePoint(const RECT& r, int i)
{
    int xs[3] = { r.left - 1, (r.left + r.right) / 2, r.right };
    int ys[3] = { r.top - 1, (r.top + r.bottom) / 2, r.bottom };
    static const int kx[8] = { 0, 1, 2, 2, 2, 1, 0, 0 }, ky[8] = { 0, 0, 0, 1, 2, 2, 2, 1 };
    return POINT{ xs[kx[i]], ys[ky[i]] };
}

// Selection handle under p, -1 if none. The whole border is grabbable: a band along each
// edge (10 px outside, 5 px inside, at 100% scaling) resizes that edge, and a larger box at
// each corner (12 px inside) resizes both. Corners win over edges. The inside part stays
// thin so drawing near the border still draws.
static int SelHandleAt(POINT p)
{
    if (!Finished()) return -1;
    int dpi = (int)DpiAt(p);
    int out = MulDiv(10, dpi, 96), in = MulDiv(5, dpi, 96), corner = MulDiv(12, dpi, 96);
    const RECT& r = g.sel;
    // Small selections: the inside reach never passes the middle, so both edges stay reachable.
    int w = r.right - r.left, h = r.bottom - r.top;
    int inX = in < w / 3 ? in : w / 3, inY = in < h / 3 ? in : h / 3;
    int cX = corner < w / 3 ? corner : w / 3, cY = corner < h / 3 ? corner : h / 3;
    if (p.x < r.left - out || p.x >= r.right + out || p.y < r.top - out || p.y >= r.bottom + out) return -1;
    bool cl = p.x < r.left + cX, cr = p.x >= r.right - cX, ct = p.y < r.top + cY, cb = p.y >= r.bottom - cY;
    bool nearL = p.x < r.left + inX, nearR = p.x >= r.right - inX;
    bool nearT = p.y < r.top + inY, nearB = p.y >= r.bottom - inY;
    // A corner needs the point near both of its edges, within the larger corner reach.
    if ((nearL || nearT) && cl && ct) return 0;
    if ((nearR || nearT) && cr && ct) return 2;
    if ((nearR || nearB) && cr && cb) return 4;
    if ((nearL || nearB) && cl && cb) return 6;
    if (nearT) return 1;
    if (nearR) return 3;
    if (nearB) return 5;
    if (nearL) return 7;
    return -1;
}

static int ShapeCorners(const RECT& r, POINT* out)   // clockwise from the top left
{
    out[0] = POINT{ r.left, r.top };
    out[1] = POINT{ r.right - 1, r.top };
    out[2] = POINT{ r.right - 1, r.bottom - 1 };
    out[3] = POINT{ r.left, r.bottom - 1 };
    return 4;
}

// What a shape's box and handles go around: its bounds hold room for its shadow too.
static RECT ShapeBox(const Shape& sh)
{
    RECT r = sh.bounds;
    if (sh.tool != TOOL_BLUR) InflateRect(&r, -kShadowReach, -kShadowReach);
    return r;
}

// Pen strokes and texts have no handles of their own: the corners of their box scale them.
static int ShapeHandles(const Shape* sh, POINT* out)
{
    const ITool* t = ToolById(sh->tool);
    const int n = t ? t->Handles(sh, out) : 0;
    return n ? n : ShapeCorners(ShapeBox(*sh), out);
}

static int ShapeHandleAt(POINT p)
{
    if (g.picked < 0 || g.picked >= g.doc.count) return -1;
    POINT hp[kMaxHandles];
    int n = ShapeHandles(&g.doc.shapes[g.picked], hp);
    for (int i = 0; i < n; i++) {
        int d = Px(8, DpiAt(hp[i]));
        if (p.x >= hp[i].x - d && p.x <= hp[i].x + d && p.y >= hp[i].y - d && p.y <= hp[i].y + d) return i;
    }
    return -1;
}

static int ShapeAt(POINT p) { return DocHitTest(&g.doc, p, Px(6, DpiAt(p))); }

// The placed text under p, -1 if none.
static int TextAt(POINT p)
{
    for (int i = g.doc.count - 1; i >= 0; i--)
        if (g.doc.shapes[i].tool == TOOL_TEXT && ToolById(TOOL_TEXT)->HitTest(&g.doc.shapes[i], p, Px(4, DpiAt(p)))) return i;
    return -1;
}

// ---- painting ----

static int LineWidth(UINT dpi) { return dpi >= 144 ? 2 : 1; }

// The outer edges of the white frame on monitor m. The frame lies outside the selection; where the selection reaches the
// monitor's edge it lies inside, or nobody would see it. An edge on another monitor ends up outside of m.
static bool FrameBox(const View& v, const MonitorFrame& m, RECT* out)
{
    RECT t;
    if (!v.shown || !IntersectRect(&t, &v.rc, &m.rc)) return false;
    const int lw = LineWidth(m.dpi), away = 100;
    const RECT &r = v.rc, &k = m.rc;
    out->left = r.left < k.left ? k.left - away : r.left - lw > k.left ? r.left - lw : k.left + 1;
    out->top = r.top < k.top ? k.top - away : r.top - lw > k.top ? r.top - lw : k.top + 1;
    out->right = r.right > k.right ? k.right + away : r.right + lw < k.right ? r.right + lw : k.right - 1;
    out->bottom = r.bottom > k.bottom ? k.bottom + away : r.bottom + lw < k.bottom ? r.bottom + lw : k.bottom - 1;
    return true;
}

// The grips on monitor m, in the order of HandlePoint: two arms for a corner, one bar for a side. Empty where none is.
static void Grips(const View& v, const MonitorFrame& m, RECT (*out)[2])
{
    ZeroMemory(out, 8 * sizeof(out[0]));
    RECT o;
    if (!v.grips || !FrameBox(v, m, &o)) return;
    const int t = Px(3, m.dpi), grow = t - LineWidth(m.dpi);
    if (o.left > m.rc.left + grow) o.left -= grow;
    if (o.top > m.rc.top + grow) o.top -= grow;
    if (o.right < m.rc.right - grow) o.right += grow;
    if (o.bottom < m.rc.bottom - grow) o.bottom += grow;
    const int w = o.right - o.left, h = o.bottom - o.top, full = Px(20, m.dpi), third = (w < h ? w : h) / 3;
    const int arm = (int)((full < third ? full : third) * v.grip + .5f), half = (int)(Px(12, m.dpi) * v.grip + .5f);
    const int mx = (v.rc.left + v.rc.right) / 2, my = (v.rc.top + v.rc.bottom) / 2;
    if (arm < t) return;
    for (int i = 0; i < 4; i++) {
        const bool right = i == 1 || i == 2, low = i >= 2;
        const int x0 = right ? o.right - arm : o.left, y0 = low ? o.bottom - arm : o.top;
        const int x1 = right ? o.right - t : o.left, y1 = low ? o.bottom - t : o.top;
        out[2 * i][0] = RECT{ x0, y1, x0 + arm, y1 + t };
        out[2 * i][1] = RECT{ x1, y0, x1 + t, y0 + arm };
    }
    const int room = Px(96, m.dpi);
    if (w >= room) {
        out[1][0] = RECT{ mx - half, o.top, mx + half, o.top + t };
        out[5][0] = RECT{ mx - half, o.bottom - t, mx + half, o.bottom };
    }
    if (h >= room) {
        out[3][0] = RECT{ o.right - t, my - half, o.right, my + half };
        out[7][0] = RECT{ o.left, my - half, o.left + t, my + half };
    }
}

// A rectangle's outline, w px wide, inside r.
static void Outline(Canvas* c, const RECT& r, int w, DWORD rgb, int alpha)
{
    const RECT side[4] = { { r.left, r.top, r.right, r.top + w }, { r.left, r.bottom - w, r.right, r.bottom },
                           { r.left, r.top + w, r.left + w, r.bottom - w }, { r.right - w, r.top + w, r.right, r.bottom - w } };
    for (RECT s : side)
        if (IntersectRect(&s, &s, &c->clip)) {
            OffsetRect(&s, -c->ox, -c->oy);
            FillBox(c->px, c->stride, s, rgb, alpha);
        }
}

// White with a dark line around it: visible on every picture.
static void DrawFrame(Canvas* c, const MonitorFrame& m)
{
    RECT o, t;
    if (!FrameBox(g.view, m, &o)) return;
    const int lw = LineWidth(m.dpi);
    Outline(c, o, lw, 0xFFFFFF, 255);
    InflateRect(&o, 1, 1);
    Outline(c, o, 1, 0x000000, 153);
    RECT grips[8][2];
    Grips(g.view, m, grips);
    for (const auto& k : grips) {
        UnionRect(&t, &k[0], &k[1]);
        InflateRect(&t, 2, 2);
        if (IsRectEmpty(&k[0]) || !IntersectRect(&t, &t, &c->clip)) continue;
        for (int pass = 0; pass < 2; pass++) {
            for (const RECT& r : k) {
                const float d = pass ? 0.f : 1.f;
                if (!IsRectEmpty(&r)) CanvasRoundRect(c, r.left - d, r.top - d, r.right + d, r.bottom + d, lw + d);
            }
            CanvasFill(c, pass ? 0xFFFFFF : 0x000000, pass ? 255 : 153);
        }
    }
}

static void DrawHandle(Canvas* c, POINT p)
{
    const float cx = p.x + 0.5f, cy = p.y + 0.5f, r = Px(12, DpiAt(p)) * 0.5f, line = DpiAt(p) / 96.f;
    CanvasDisc(c, cx, cy, r + line);
    CanvasFill(c, 0x000000, 90);
    CanvasDisc(c, cx, cy, r);
    CanvasFill(c, 0xFFFFFF);
    CanvasDisc(c, cx, cy, r - 2 * line);
    CanvasFill(c, g_look.accent);
}

static void DrawBox(Canvas* c, RECT r)
{
    InflateRect(&r, 1, 1);
    Outline(c, r, 1, 0xFFFFFF, 255);
    InflateRect(&r, 1, 1);
    Outline(c, r, 1, 0x000000, 128);
}

// The annotations inside the selection, the shape being made, the caret, and the box and handles of the picked shape.
static void DrawAnnotations(Canvas* band)
{
    Canvas c = *band;
    RECT t;
    if (CanvasClip(&c, g.view.rc)) {
        DrawShapes(g.doc.shapes, g.doc.count, &c);
        if (g.liveActive && IntersectRect(&t, &g.live.bounds, &c.clip)) DrawShapeOver(&g.live, g.doc.shapes, g.doc.count, &c);
        if (g.typed.text) {
            RECT lines[32];
            const int n = g.typed.selectionRects(lines, 32);
            for (int i = 0; i < n; i++) CanvasRoundRect(&c, (float)lines[i].left, (float)lines[i].top, (float)lines[i].right, (float)lines[i].bottom, 0);
            if (n) CanvasFill(&c, g_look.accent, 110);
            if (g.caretOn && !g.typed.selected()) {
                const RECT k = g.typed.caretRect(g.typed.caret);
                CanvasRoundRect(&c, (float)k.left, (float)k.top, (float)k.right, (float)k.bottom, 0);
                CanvasFill(&c, g.typed.text->color);
            }
        }
    }
    if (g.typed.text) DrawBox(band, ShapeBox(*g.typed.text));
    if (g.picked >= 0 && g.picked < g.doc.count) {
        const Shape* sh = &g.doc.shapes[g.picked];
        DrawBox(band, ShapeBox(*sh));
        POINT hp[kMaxHandles];
        int n = ShapeHandles(sh, hp);
        for (int i = 0; i < n; i++) DrawHandle(band, hp[i]);
    }
}

// The screen without the bars, for r inside monitor m and at most kBand rows, into the band: the frozen picture, dimmed
// outside the selection, and the annotations. c becomes the canvas on it.
static bool Compose(const MonitorFrame& m, const RECT& r, Canvas* c)
{
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (w > g.bandW || h > kBand || !m.img.px) return false;
    RECT in;
    const bool lit = g.view.shown && IntersectRect(&in, &g.view.rc, &r);
    for (int y = r.top; y < r.bottom; y++) {
        const DWORD* src = m.img.px + (SIZE_T)(y - m.rc.top) * m.img.w + (r.left - m.rc.left);
        DWORD* dst = g.band + (SIZE_T)(y - r.top) * g.bandW;
        if (!lit || y < in.top || y >= in.bottom) {
            DimRow(dst, src, w, g.dim);
            continue;
        }
        const int a = in.left - r.left, b = in.right - r.left;
        DimRow(dst, src, a, g.dim);
        CopyMemory(dst + a, src + a, (SIZE_T)(b - a) * sizeof(DWORD));
        DimRow(dst + b, src + b, w - b, g.dim);
    }
    SetViewportOrgEx(g.bandDC, -r.left, -r.top, nullptr);
    if (!CanvasInit(c, g.band, g.bandW, r.left, r.top, r, g.bandDC, g.mask, g.bandW * kBand)) return false;
    c->source = &g_source;
    if (g.view.shown) DrawAnnotations(c);
    return true;
}

// Reads what lies under a bar, for its acrylic.
static const DWORD* Scene(const RECT& r, int* stride)
{
    Canvas c;
    if (!Compose(*g.scene, r, &c)) return nullptr;
    GdiFlush();
    *stride = g.bandW;
    return g.band;
}

static Panel* const kPanels[] = { &g.label, &g.capture, &g.bar, &g.fly.p, &g.tip };   // the topmost last

static int Alpha256(const Panel* p) { return (int)(p->alpha * 256 + .5f); }
static int Shift(const Panel* p) { return (int)floorf(p->from * (1 - EaseEnter(p->show)) + .5f); }

// r in virtual-screen pixels, on w's monitor.
static void PaintRect(const OverlayWindow* w, HDC dc, const RECT& r)
{
    const MonitorFrame& m = *w->frame;
    for (int top = r.top; top < r.bottom; top += kBand) {
        const RECT b = { r.left, top, r.right, top + kBand < r.bottom ? top + kBand : r.bottom };
        Canvas c;
        if (!Compose(m, b, &c)) return;
        DrawFrame(&c, m);
        GdiFlush();
        for (const Panel* p : kPanels)
            if (p->monitor == w - g.win) LayerBlend(&p->layer, g.band, g.bandW, b, Alpha256(p), Shift(p));
        SetViewportOrgEx(g.bandDC, 0, 0, nullptr);
        BitBlt(dc, b.left - m.rc.left, b.top - m.rc.top, b.right - b.left, b.bottom - b.top, g.bandDC, 0, 0, SRCCOPY);
    }
}

// Draws the bars whose picture is out of date.
static void PaintPanels(int monitor)
{
    for (Panel* p : kPanels) {
        if (p->monitor != monitor || p->alpha <= 0) continue;
        const bool bar = p != &g.tip && p != &g.label;
        const int focus = g.focusId && p == PanelOf(g.focusOn) ? g.focusId : UI_NONE;
        g.scene = &g.frames[monitor];
        PanelDraw(p, bar ? &g.ui : nullptr, *g.s, p == &g.fly.p ? &g.fly : nullptr, focus, g.s->barStyle == BAR_BLUR,
                  g.frames[monitor].rc, Scene);
    }
}

static void Paint(OverlayWindow* w)
{
    if (g.done || !w->frame->img.px) {   // after Finish the frames may be freed
        ValidateRect(w->hwnd, nullptr);
        return;
    }
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    PaintPanels((int)(w - g.win));
    // Compose each invalid rectangle on its own: a moving selection edge invalidates thin
    // strips, and their bounding box could be most of the screen.
    HRGN rgn = CreateRectRgn(0, 0, 0, 0);
    int kind = GetUpdateRgn(w->hwnd, rgn, FALSE);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w->hwnd, &ps);
    alignas(8) BYTE stack[sizeof(RGNDATAHEADER) + 256 * sizeof(RECT)];
    RGNDATA* rd = (RGNDATA*)stack;
    DWORD need = kind > NULLREGION ? GetRegionData(rgn, 0, nullptr) : 0;
    const RECT* list = &ps.rcPaint;
    DWORD n = 1;
    if (need && need <= sizeof(stack) && GetRegionData(rgn, need, rd)) {
        list = (const RECT*)rd->Buffer;
        n = rd->rdh.nCount;
    }
    for (DWORD i = 0; i < n; i++) {
        RECT r = list[i];
        OffsetRect(&r, w->frame->rc.left, w->frame->rc.top);
        if (IntersectRect(&r, &r, &w->frame->rc)) PaintRect(w, dc, r);
    }
    EndPaint(w->hwnd, &ps);
    DeleteObject(rgn);
    if (!g.ready) return;
    QueryPerformanceCounter(&t1);
    long long d = t1.QuadPart - t0.QuadPart;
    g.paints++;
    g.paintTicks += d;
    if (d > g.paintMaxTicks) g.paintMaxTicks = d;
    if (g.dragPaints++ && g.now - g.dragLast > g.dragGap) g.dragGap = g.now - g.dragLast;
    g.dragLast = g.now;
}

// ---- repainting only what changed ----

static void Invalidate(const RECT& r)
{
    for (int i = 0; i < g.count; i++) {
        RECT t;
        if (!g.win[i].shown || !IntersectRect(&t, &r, &g.frames[i].rc)) continue;
        OffsetRect(&t, -g.frames[i].rc.left, -g.frames[i].rc.top);
        InvalidateRect(g.win[i].hwnd, &t, FALSE);
    }
}

// The area between two highlights, the frame lines that moved, and the grips that did.
static void InvalidateView(const View& a, const View& b)
{
    HRGN all = CreateRectRgn(0, 0, 0, 0), t = CreateRectRgn(0, 0, 0, 0);
    for (int i = 0; i < g.count; i++) {
        const MonitorFrame& m = g.frames[i];
        if (!g.win[i].shown) continue;
        RECT ra, rb;
        const bool ha = FrameBox(a, m, &ra), hb = FrameBox(b, m, &rb);
        if (!ha && !hb) continue;
        const int k = LineWidth(m.dpi) + 3;
        if (!ha) ra = rb;
        if (!hb) rb = ra;
        if (ha != hb) {
            Invalidate(RECT{ ra.left - k, ra.top - k, ra.right + k, ra.bottom + k });
        } else if (!EqualRect(&a.rc, &b.rc)) {
            SetRectRgn(all, a.rc.left - k, a.rc.top - k, a.rc.right + k, a.rc.bottom + k);
            SetRectRgn(t, b.rc.left - k, b.rc.top - k, b.rc.right + k, b.rc.bottom + k);
            CombineRgn(all, all, t, RGN_XOR);
            SetRectRgn(t, m.rc.left, m.rc.top, m.rc.right, m.rc.bottom);
            CombineRgn(all, all, t, RGN_AND);
            OffsetRgn(all, -m.rc.left, -m.rc.top);
            InvalidateRgn(g.win[i].hwnd, all, FALSE);
            for (const RECT& r : { ra, rb }) {
                if (a.rc.left != b.rc.left) Invalidate(RECT{ r.left - k, r.top - k, r.left + k, r.bottom + k });
                if (a.rc.right != b.rc.right) Invalidate(RECT{ r.right - k, r.top - k, r.right + k, r.bottom + k });
                if (a.rc.top != b.rc.top) Invalidate(RECT{ r.left - k, r.top - k, r.right + k, r.top + k });
                if (a.rc.bottom != b.rc.bottom) Invalidate(RECT{ r.left - k, r.bottom - k, r.right + k, r.bottom + k });
            }
        }
        RECT ga[8][2], gb[8][2];
        Grips(a, m, ga);
        Grips(b, m, gb);
        for (int j = 0; j < 8; j++) {
            if (!memcmp(ga[j], gb[j], sizeof(ga[j]))) continue;
            for (const auto* set : { &ga[j], &gb[j] }) {
                RECT r;
                UnionRect(&r, &(*set)[0], &(*set)[1]);
                InflateRect(&r, 2, 2);
                Invalidate(r);
            }
        }
    }
    DeleteObject(all);
    DeleteObject(t);
}

// A panel's acrylic shows the screen around it too.
static RECT Reach(const Panel* p)
{
    RECT r = p->box;
    InflateRect(&r, Px(80, p->dpi), Px(80, p->dpi));
    return r;
}

static void RefreshPanel(Panel* p)
{
    const int a = Alpha256(p);
    RECT now = {};
    if (a > 0) {
        now = LayerFull(p->box, p->dpi);
        OffsetRect(&now, 0, Shift(p));
    }
    if (a == p->drawnAlpha && EqualRect(&now, &p->drawn) && !(a > 0 && (p->stale || p->stalePlate))) return;
    if (!IsRectEmpty(&p->drawn)) Invalidate(p->drawn);
    if (a > 0) Invalidate(now);
    p->drawn = now;
    p->drawnAlpha = a;
}

static void Refresh()
{
    View v = {};
    v.shown = Highlight(&v.rc);
    v.grips = Finished();
    v.grip = v.grips ? EaseEnter(g.grip) : 0;
    if (v.shown && g.glideT < 1) {
        const float t = EaseMove(g.glideT);
        const LONG *a = &g.glideFrom.left, *b = &g.glideTo.left;
        for (int i = 0; i < 4; i++) (&v.rc.left)[i] = a[i] + (LONG)floorf((b[i] - a[i]) * t + .5f);
    }
    if (!v.shown) SetRectEmpty(&v.rc);
    RECT a, b;
    for (Panel* p : { &g.capture, &g.bar, &g.fly.p }) {
        if (p->alpha <= 0) continue;
        const RECT reach = Reach(p);
        IntersectRect(&a, &g.view.rc, &reach);
        IntersectRect(&b, &v.rc, &reach);
        if (!EqualRect(&a, &b) || (IntersectRect(&a, &g.dirty, &v.rc) && IntersectRect(&a, &a, &reach))) p->stalePlate = true;
    }
    if (memcmp(&v, &g.view, sizeof(v))) InvalidateView(g.view, v);
    g.view = v;
    if (!IsRectEmpty(&g.dirty)) Invalidate(g.dirty);
    SetRectEmpty(&g.dirty);
    for (Panel* p : kPanels) RefreshPanel(p);
}

// ---- annotation ----

// from: index of the changed shape, g.doc.count for the live one. Blurs below it do not show it.
static void DirtyRect(const RECT& r, int from = 0)
{
    UnionRect(&g.dirty, &g.dirty, &r);
    // A blur shows the shapes under it, and its effect spreads past their edges. A change
    // that touches a blur repaints the whole blur.
    for (bool grew = true; grew;) {
        grew = false;
        for (int i = from; i <= g.doc.count; i++) {
            const Shape* s = i < g.doc.count ? &g.doc.shapes[i] : g.liveActive ? &g.live : nullptr;
            RECT t, u;
            if (!s || s->tool != TOOL_BLUR || !IntersectRect(&t, &s->bounds, &g.dirty)) continue;
            UnionRect(&u, &g.dirty, &s->bounds);
            if (!EqualRect(&u, &g.dirty)) {
                g.dirty = u;
                grew = true;
            }
        }
    }
}

// A shape plus the room for its box and handles.
static void DirtyShape(const Shape* s)
{
    RECT r = s->bounds;
    const int pad = Px(9, DpiAt(POINT{ r.left, r.top })) + 3;
    InflateRect(&r, pad, pad);
    DirtyRect(r, s == &g.live ? g.doc.count : (int)(s - g.doc.shapes));
}

static void Unpick()
{
    if (g.picked >= 0 && g.picked < g.doc.count) DirtyShape(&g.doc.shapes[g.picked]);
    g.picked = -1;
}

// Typed characters belong to a text only while one is open, so letters stay shortcuts under every input method.
static void InputMethod(bool on)
{
    typedef BOOL(WINAPI* AssociateFn)(HWND, HIMC, DWORD);
    static AssociateFn associate;
    if (!associate) {
        HMODULE dll = LoadLibraryExW(L"imm32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        associate = dll ? (AssociateFn)(void*)GetProcAddress(dll, "ImmAssociateContextEx") : nullptr;
    }
    for (int i = 0; associate && i < g.count; i++)
        if (g.win[i].hwnd) associate(g.win[i].hwnd, nullptr, on ? IACE_DEFAULT : 0);
}

static void CaretMoved()
{
    if (!g.typed.text) return;
    DirtyShape(g.typed.text);
    g.caretOn = true;
    g.caretDue = g.now + GetCaretBlinkTime();
}

static void OpenText(Shape* s, int index)
{
    g.typed.open(s);
    g.typedIndex = index;
    InputMethod(true);
    CaretMoved();
}

static void CloseText()
{
    if (!g.typed.text) return;
    DirtyShape(g.typed.text);
    g.typed.close();
    InputMethod(false);
}

static void CommitText()
{
    if (!g.typed.text) return;
    const int i = g.typedIndex;
    CloseText();
    if (i >= 0) {   // a placed text
        Shape* sh = &g.doc.shapes[i];
        if (!sh->len) {   // emptied: undo brings the text back as it was
            ShapeFree(sh);
            *sh = g.before;
            ZeroMemory(&g.before, sizeof(g.before));
            DocDelete(&g.doc, i);
            return;
        }
        const Shape& b = g.before;
        const bool same = sh->len == b.len && !memcmp(sh->text, b.text, (SIZE_T)b.len * sizeof(wchar_t)) &&
                          sh->color == b.color && sh->fontPx == b.fontPx && !lstrcmpiW(sh->face, b.face) &&
                          sh->bold == b.bold && sh->italic == b.italic && sh->underline == b.underline;
        if (same) ShapeFree(&g.before);
        else if (!DocModify(&g.doc, i, &g.before)) LogError(L"out of memory, no undo for this text");
        return;
    }
    g.liveActive = false;
    if (!g.live.len) ShapeFree(&g.live);
    else if (!DocAdd(&g.doc, &g.live)) LogError(L"out of memory, text dropped");
}

// Drops the shape being drawn, or what was typed since the text opened.
static void DiscardLive()
{
    if (g.typed.text && g.typedIndex >= 0) {
        Shape* sh = g.typed.text;
        CloseText();
        ShapeFree(sh);
        *sh = g.before;
        ZeroMemory(&g.before, sizeof(g.before));
        DirtyShape(sh);
        return;
    }
    CloseText();
    if (g.liveActive) DirtyShape(&g.live);
    ShapeFree(&g.live);
    g.liveActive = false;
}

// Widths and the font size are in pixels at 100% scaling; a 125% monitor gets 25% more.
static int StrokeWidth(POINT p)
{
    int w = Px(g.widthPx, DpiAt(p));
    return w < 1 ? 1 : w;
}

static int FontPx(POINT p) { return Px(g.text.size, DpiAt(p)); }

static void SetTool(int tool)
{
    CommitText();
    if (tool != TOOL_SELECT) Unpick();
    g.tool = tool;
}

static DWORD CurrentColor()
{
    return g.colorIndex < g.s->paletteCount ? g.s->palette[g.colorIndex] : g.customColor;
}

// The text being typed or the picked shape: what the bar's options apply to.
static Shape* StyleTarget()
{
    if (g.typed.text) return g.typed.text;
    return g.picked >= 0 && g.picked < g.doc.count ? &g.doc.shapes[g.picked] : nullptr;
}

// The bar shows the options of the shape that was just picked.
static void AdoptStyle(const Shape* sh)
{
    if (sh->tool == TOOL_BLUR || sh->count <= 0) return;
    const int dpi = (int)DpiAt(sh->pts[0]);
    g.colorIndex = 0;
    while (g.colorIndex < g.s->paletteCount && g.s->palette[g.colorIndex] != sh->color) g.colorIndex++;
    if (g.colorIndex == g.s->paletteCount) g.customColor = sh->color;
    if (sh->tool == TOOL_TEXT) {
        lstrcpynW(g.text.face, sh->face, LF_FACESIZE);
        g.text.size = Limit(MulDiv(sh->fontPx, 96, dpi), 6, 200);
        g.text.bold = sh->bold;
        g.text.italic = sh->italic;
        g.text.underline = sh->underline;
    } else {
        g.widthPx = Limit(MulDiv(sh->width, 96, dpi), kMinStrokeWidth, kMaxStrokeWidth);
    }
}

static void Pick(int i)
{
    if (i == g.picked) return;
    Unpick();
    if (i < 0) return;
    g.picked = i;
    DirtyShape(&g.doc.shapes[i]);
    AdoptStyle(&g.doc.shapes[i]);
}

static void ApplyStyle(Shape* sh, bool color, bool width)
{
    DirtyShape(sh);
    if (color) sh->color = CurrentColor();
    if (width && sh->tool != TOOL_TEXT && sh->tool != TOOL_BLUR && sh->count > 0) sh->width = StrokeWidth(sh->pts[0]);
    ShapeUpdate(sh);
    DirtyShape(sh);
}

// Gives a text shape the bar's font, size, bold, italic and underline.
static void ApplyText(Shape* sh)
{
    DirtyShape(sh);
    lstrcpynW(sh->face, g.text.face, LF_FACESIZE);
    sh->bold = g.text.bold;
    sh->italic = g.text.italic;
    sh->underline = g.text.underline;
    if (sh->count > 0) sh->fontPx = FontPx(sh->pts[0]);
    ShapeUpdate(sh);
    DirtyShape(sh);
}

// Applies f to the style target, as one undo step.
template <class F> static void Restyle(F f)
{
    Shape* sh = StyleTarget();
    if (!sh) return;
    if (g.typed.text) {   // committing the text makes the step
        f(sh);
        CaretMoved();
        return;
    }
    Shape was;
    if (!ShapeCopy(&was, sh)) return;
    f(sh);
    DocModify(&g.doc, g.picked, &was);
}

static void RestyleText()
{
    Restyle([](Shape* sh) {
        if (sh->tool == TOOL_TEXT) ApplyText(sh);
    });
}

static void SetColor(int index)
{
    g.colorIndex = index;
    Restyle([](Shape* sh) { ApplyStyle(sh, true, false); });
}

static void SetWidth(int w)
{
    w = Limit(w, kMinStrokeWidth, kMaxStrokeWidth);
    if (w == g.widthPx) return;
    g.widthPx = w;
    Restyle([](Shape* sh) { ApplyStyle(sh, false, true); });
}

static void Undo(bool redo)
{
    if (g.typed.text) {
        DirtyShape(g.typed.text);
        g.typed.undo(redo);
        ShapeUpdate(g.typed.text);
        CaretMoved();
        return;
    }
    Unpick();
    RECT d = {};
    if (redo ? DocRedo(&g.doc, &d) : DocUndo(&g.doc, &d)) {
        InflateRect(&d, 2, 2);
        DirtyRect(d);
    }
}

// ---- modes, and the end ----

static void SelectRect(const RECT& r)
{
    CommitText();
    g.sel = r;
    g.hasSel = true;
}

static void ClearSelection()
{
    CommitText();
    Unpick();
    g.hasSel = false;
    g.dragging = false;
    g.pressed = false;
}

static void CloseFlyout() { g.fly.p.up = false; }

static void SetMode(int mode)
{
    g.mode = mode;
    g.pick = -1;
    ClearSelection();
}

static void Opacity(OverlayWindow* w, float a)
{
    SetLayeredWindowAttributes(w->hwnd, 0, (BYTE)(a * 255 + .5f), LWA_ALPHA);
}

static void Finish(OverlayAction a)
{
    if (g.done) return;
    if (a != OVERLAY_CANCEL) CommitText();
    if (g.grab == GRAB_DRAW) DiscardLive();   // a shape still being dragged is not part of the result
    g.grab = GRAB_NONE;
    g.action = a;
    g.done = true;
    // Hand the foreground back to the window the user was in before hiding. Hiding the
    // foreground window otherwise lets Windows pick the next one, which can be the taskbar
    // for a moment, and the taskbar then flickers.
    if (g.prevForeground && IsWindow(g.prevForeground) && IsWindowVisible(g.prevForeground))
        SetForegroundWindow(g.prevForeground);
    if (a == OVERLAY_CANCEL && g_look.animations && g.ready) {   // the live screen comes back; clicks reach it already
        for (int i = 0; i < g.count; i++)
            if (g.win[i].shown)
                SetWindowLongPtrW(g.win[i].hwnd, GWL_EXSTYLE, GetWindowLongPtrW(g.win[i].hwnd, GWL_EXSTYLE) | WS_EX_TRANSPARENT);
        LARGE_INTEGER t0, t, f;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        for (float left = 1; left > 0;) {
            for (int i = 0; i < g.count; i++)
                if (g.win[i].shown) Opacity(&g.win[i], g.win[i].fade * left);
            if (FAILED(DwmFlush())) break;
            QueryPerformanceCounter(&t);
            left = 1 - (t.QuadPart - t0.QuadPart) * 1000.f / f.QuadPart / kFade;
        }
    }
    // No WM_QUIT: a message box shown later on this thread would close at once.
    for (int i = 0; i < g.count; i++)
        if (g.win[i].hwnd) ShowWindow(g.win[i].hwnd, SW_HIDE);
}

static void FillResult(OverlayResult* out)
{
    out->selection = g.sel;
    out->mode = g.mode;
    out->customColor = g.customColor;
    out->textStyle = g.text;
    out->shapes = g.doc.shapes;
    out->shapeCount = g.doc.count;
}

static bool Tick(float ms);

static void PaintNow()
{
    for (int i = 0; i < g.count; i++)
        if (g.win[i].shown) UpdateWindow(g.win[i].hwnd);
}

// Ends the overlay with action a, or for Save As and a Copy that keeps the overlay open,
// runs the export now and closes only when it says so.
static void Act(OverlayAction a)
{
    if (g.done || g.exporting) return;
    bool inline_ = g.exportNow && (a == OVERLAY_SAVE_AS || (a == OVERLAY_COPY && !g.s->closeAfterCopy));
    if (!inline_) {
        Finish(a);
        return;
    }
    if (GetCapture()) ReleaseCapture();
    CommitText();
    if (g.grab == GRAB_DRAW) DiscardLive();
    g.grab = GRAB_NONE;
    g.pressed = g.dragging = false;
    CloseFlyout();
    Tick(kMove);   // no frame comes while a dialog is open
    PaintNow();
    OverlayResult now = {};
    FillResult(&now);
    // The Save As dialog is modal to one window; the others are disabled too so no click
    // reaches them. Disabling drops the keyboard focus, which is given back below.
    bool dialog = a == OVERLAY_SAVE_AS;
    HWND focus = GetFocus();
    const DWORD clip = GetClipboardSequenceNumber();
    g.exporting = true;
    if (dialog)
        for (int i = 0; i < g.count; i++) EnableWindow(g.win[i].hwnd, FALSE);
    bool close = g.exportNow(a, &now, g.exportCtx);
    if (dialog)
        for (int i = 0; i < g.count; i++) EnableWindow(g.win[i].hwnd, TRUE);
    g.exporting = false;
    if (close) {
        Finish(OVERLAY_DONE);
        return;
    }
    if (GetClipboardSequenceNumber() != clip) g.copiedUntil = g.now + 1000;
    if (!focus) {
        POINT c = { (g.sel.left + g.sel.right) / 2, (g.sel.top + g.sel.bottom) / 2 };
        focus = OverlayWindowAt(c);
    }
    SetForegroundWindow(focus);
    SetFocus(focus);
}

// ---- the bars ----

static UiState Ui()
{
    UiState u;
    ZeroMemory(&u, sizeof(u));
    const Shape* sh = StyleTarget();
    u.mode = g.mode;
    u.tool = g.tool;
    u.inkFor = sh ? sh->tool : g.tool;
    u.colorIndex = g.colorIndex;
    u.color = CurrentColor();
    u.custom = g.customColor;
    u.width = g.widthPx;
    lstrcpynW(u.text.face, g.text.face[0] ? g.text.face : g.s->font, LF_FACESIZE);
    u.text.size = g.text.size;
    u.text.bold = g.text.bold;
    u.text.italic = g.text.italic;
    u.text.underline = g.text.underline;
    u.canUndo = g.typed.text || DocCanUndo(&g.doc);
    u.canRedo = !g.typed.text && DocCanRedo(&g.doc);
    u.copied = g.now < g.copiedUntil;
    return u;
}

static void Notify(DWORD event, int on, int id)
{
    const Panel* p = PanelOf(on);
    HWND hwnd = p ? g.win[p->monitor].hwnd : nullptr;
    long child = 0;
    for (int o = ON_CAPTURE; hwnd && o <= on; o++) {   // counts as AccessGet does
        const Panel* q = PanelOf(o);
        for (int i = 0; q->up && q->monitor == p->monitor && i < q->count; i++) {
            if (!q->items[i].id) continue;
            child++;
            if (o == on && q->items[i].id == id) {
                NotifyWinEvent(event, hwnd, OBJID_CLIENT, child);
                return;
            }
        }
    }
}

static void SetFocusItem(int on, int id)
{
    if (g.focusOn == on && g.focusId == id) return;
    if (Panel* p = PanelOf(g.focusOn)) p->stale = true;
    g.focusOn = id ? on : ON_NONE;
    g.focusId = id;
    Panel* p = PanelOf(g.focusOn);
    if (!p) return;
    p->stale = true;
    if (GetFocus() && GetFocus() != g.win[p->monitor].hwnd) SetFocus(g.win[p->monitor].hwnd);
    Notify(EVENT_OBJECT_FOCUS, on, id);
}

static void OpenFlyout(int kind, int opener)
{
    if (g.fly.p.up && g.fly.opener == opener) {
        CloseFlyout();
        return;
    }
    Flyout& f = g.fly;
    f.kind = kind;
    f.opener = opener;
    f.first = 0;
    f.p.up = true;
    f.p.count = 0;
    f.p.show = f.p.alpha = 0;
    g.flyNew = true;
    g.typeLen = 0;
    if (kind == FLY_INK && HsvToRgb(f.hue, f.sat, f.val) != g.customColor) RgbToHsv(g.customColor, &f.hue, &f.sat, &f.val);
}

static void PickRow(int row)
{
    if (g.fly.kind == FLY_FONTS) {
        if (!FontAt(row)[0]) return;
        lstrcpynW(g.text.face, FontAt(row), LF_FACESIZE);
    } else if (SizeAt(row)) {
        g.text.size = SizeAt(row);
    }
    RestyleText();
}

// What a button does, for the mouse, the keyboard and screen readers.
static void Press(int id)
{
    const Panel* from = g.fly.p.up ? &g.fly.p : g.bar.up ? &g.bar : &g.capture;
    const int here = Limit(from->monitor, 0, g.count - 1);
    switch (id) {
    case UI_MODE_MENU: OpenFlyout(FLY_MODES, id); return;
    case UI_FULL_MENU: OpenFlyout(FLY_SCREENS, id); return;
    case UI_INK: OpenFlyout(FLY_INK, id); return;
    case UI_FONT: OpenFlyout(FLY_FONTS, id); return;
    case UI_FONT_SIZE: OpenFlyout(FLY_SIZES, id); return;
    case UI_SAVE_MENU: OpenFlyout(FLY_SAVE, id); return;
    case UI_MORE: OpenFlyout(FLY_MORE, id); return;
    case UI_SPECTRUM:
    case UI_HUE:
    case UI_WIDTH: return;
    }
    if (id >= UI_COLOR && id < UI_SCREEN) {   // the flyout stays open: several colors can be tried
        SetColor(id - UI_COLOR);
        return;
    }
    CloseFlyout();
    if (id == UI_REGION) SetMode(MODE_REGION);
    else if (id == UI_WINDOW) SetMode(MODE_WINDOW);
    else if (id == UI_FULL) {
        SetMode(MODE_FULLSCREEN);
        SelectRect(g.s->fullscreenDefaultTarget == FS_ALL ? g.bounds : g.frames[here].rc);
    } else if (id >= UI_SCREEN && id < UI_ROW) {
        const int n = id - UI_SCREEN;
        SetMode(MODE_FULLSCREEN);
        SelectRect(n == 0 ? g.frames[here].rc : n <= g.count ? g.frames[n - 1].rc : g.bounds);
    } else if (id == UI_CLOSE) Finish(OVERLAY_CANCEL);
    else if (id == UI_COPY) Act(OVERLAY_COPY);
    else if (id == UI_SAVE) Act(OVERLAY_SAVE);
    else if (id == UI_SAVE_AS) Act(OVERLAY_SAVE_AS);
    else if (id == UI_UNDO) Undo(false);
    else if (id == UI_REDO) Undo(true);
    else if (id == UI_BOLD || id == UI_ITALIC || id == UI_UNDERLINE) {
        bool& flag = id == UI_BOLD ? g.text.bold : id == UI_ITALIC ? g.text.italic : g.text.underline;
        flag = !flag;
        RestyleText();
    } else if (id >= UI_ROW) PickRow(id - UI_ROW);
    else if (id >= UI_TOOL && id < UI_COLOR) SetTool(id - UI_TOOL);
    if (!g.done && g.focusId) Notify(EVENT_OBJECT_STATECHANGE, g.focusOn, g.focusId);
}

static void TakeCustomColor()
{
    g.customColor = HsvToRgb(g.fly.hue, g.fly.sat, g.fly.val);
    g.colorIndex = g.s->paletteCount;
    g.fly.p.stale = true;   // the marker can move without changing the color
}

// Moves a slider, the color field or the list's scroll bar to p, without an undo step: GrabUp makes one of the whole drag.
static void DragItem(int id, POINT p)
{
    Flyout& f = g.fly;
    if (id == UI_THUMB) {
        const RECT t = ListThumb(&f);
        const int top = f.p.box.top + Px(8, f.p.dpi), room = f.p.box.bottom - Px(8, f.p.dpi) - top - (t.bottom - t.top);
        const int first = room > 0 ? (int)(Unit((float)(p.y - g.grabDelta.y), (float)top, (float)(top + room)) * (f.total - f.rows) + .5f) : 0;
        g.flyNew = g.flyNew || first != f.first;
        f.first = first;
        return;
    }
    const Item* it = PanelFind(&f.p, id);
    if (!it) return;
    const float knob = Px(20, f.p.dpi) * .5f;
    const float x = Unit(p.x + .5f, it->r.left + knob, it->r.right - knob);
    if (id == UI_WIDTH) {
        g.widthPx = SliderWidth(x);
    } else {
        if (id == UI_HUE) {
            f.hue = x * 359.9f;
        } else {
            f.sat = Unit(p.x + .5f, it->r.left + .5f, it->r.right - .5f);
            f.val = 1 - Unit(p.y + .5f, it->r.top + .5f, it->r.bottom - .5f);
        }
        TakeCustomColor();
    }
    if (Shape* sh = StyleTarget()) ApplyStyle(sh, id != UI_WIDTH, id == UI_WIDTH);
}

// ---- Tick: from the state to the screen ----

static void PlaceCapture(bool changed)
{
    Panel* p = &g.capture;
    int m = MonitorIndexAt(g.cursor);
    if (m < 0 || !g.win[m].shown || g.fly.p.up || (g.focusId && g.focusOn == ON_CAPTURE)) m = p->monitor;
    const bool want = g.ready && !g.hasSel && !g.pressed && m >= 0;
    if (want && m != p->monitor && p->alpha > 0) {   // it leaves the old monitor first
        p->up = false;
        return;
    }
    const bool came = want && !p->up;
    p->up = want;
    if (!want || (!changed && !came && m == p->monitor)) return;
    const MonitorFrame& f = g.frames[m];
    if (p->monitor != m) p->count = 0;
    p->monitor = m;
    p->dpi = f.dpi;
    CaptureBarBuild(p, g.ui, f.rc.right - f.rc.left - 2 * Px(8, f.dpi));
    PanelMove(p, (f.rc.left + f.rc.right - p->box.right) / 2, f.rc.top + Px(16, f.dpi));
    p->from = -Px(12, f.dpi);
    for (int i = 0; i < p->count; i++) {
        const Item& it = p->items[i];
        if (!it.on) continue;
        const float x = (it.r.left + it.r.right) * .5f - p->box.left;
        if (x != g.pillTo) {
            g.pillFrom = came ? x : p->pill;
            g.pillTo = x;
            g.pillT = came ? 1.f : 0.f;
        }
    }
}

static void PlaceBar(bool changed)
{
    Panel* p = &g.bar;
    const bool was = p->up, moving = (g.grab == GRAB_HANDLE || g.grab == GRAB_SELECTION) && !EqualRect(&g.sel, &g.fixedSel);
    p->up = g.ready && Finished() && !moving;
    if (!p->up) return;
    const bool moved = !was || !EqualRect(&g.barSel, &g.sel);
    if (!moved && !changed) return;
    if (moved) p->monitor = BarMonitor(g.sel, g.frames, g.count, g.cursor);
    const MonitorFrame& f = g.frames[p->monitor];
    const int left = p->box.left, edge = Px(8, f.dpi);
    p->dpi = f.dpi;
    EditBarBuild(p, g.ui, *g.s, f.rc.right - f.rc.left - 2 * edge);
    const SIZE size = { p->box.right, p->box.bottom };
    RECT box = BarBox(g.sel, size, f.rc, f.dpi, g.s->toolbarPosition, &g.side);
    // Its options come and go with the tool, but the tools stay where they are.
    if (!moved) box.left = Limit(left, f.rc.left + edge, f.rc.right - edge - size.cx);
    PanelMove(p, box.left, box.top);
    p->from = Px(12, f.dpi);
    g.barSel = g.sel;
}

static void PlaceFlyout(bool changed)
{
    Flyout& f = g.fly;
    Panel* p = &f.p;
    if (!p->up) return;
    const Panel* owner = g.bar.up ? &g.bar : &g.capture;
    const Item* opener = PanelFind(owner, f.opener);
    if (!owner->up || !opener) {
        CloseFlyout();
        return;
    }
    if (!changed && !g.flyNew) return;
    const MonitorFrame& m = g.frames[owner->monitor];
    const bool opens = !p->count;
    p->monitor = owner->monitor;
    p->dpi = m.dpi;
    const int gap = Px(8, m.dpi), edge = Px(8, m.dpi);
    const int below = m.rc.bottom - edge - owner->box.bottom - gap, above = owner->box.top - gap - m.rc.top - edge;
    f.room = opens ? (below > above ? below : above) : g.flyDown ? below : above;
    FlyoutBuild(&f, g.ui, *g.s, g.frames, g.count);
    if (opens && ListOpen()) {   // start at the current row
        wchar_t size[8];
        wsprintfW(size, L"%d", g.ui.text.size);
        const int row = ListFind(&f, f.kind == FLY_FONTS ? g.ui.text.face : size);
        f.first = row - f.rows / 2;
        FlyoutBuild(&f, g.ui, *g.s, g.frames, g.count);
    }
    const int w = p->box.right, h = p->box.bottom;
    if (opens) {
        const int most = f.kind == FLY_INK ? Px(300, m.dpi) : h;   // room for the custom color, which may come later
        g.flyDown = owner == &g.capture || g.side == 1;
        if (g.flyDown ? below < most && above > below : above < most && below > above) g.flyDown = !g.flyDown;
        p->from = g.flyDown ? -Px(8, m.dpi) : Px(8, m.dpi);
    }
    const int x = Limit(opener->r.left, m.rc.left + edge, m.rc.right - edge - w);
    const int y = g.flyDown ? owner->box.bottom + gap : owner->box.top - gap - h;
    PanelMove(p, x, Limit(y, m.rc.top + edge, m.rc.bottom - edge - h));
    g.flyNew = false;
}

static void PlaceLabel()
{
    Panel* p = &g.label;
    RECT r;
    p->up = g.ready && g.s->showDimensions && Highlight(&r);
    if (!p->up) return;
    int m = MonitorIndexAt(POINT{ r.left, r.top });
    if (m < 0) m = BarMonitor(r, g.frames, g.count, g.cursor);
    const MonitorFrame& f = g.frames[m];
    if (g.glideT < 1) r = g.view.rc;   // it travels with the highlight
    const RECT& full = g.glideT < 1 ? g.glideTo : r;
    static int w, h;
    if (p->dpi != f.dpi || w != full.right - full.left || h != full.bottom - full.top || !p->count) {
        const POINT at = { p->box.left, p->box.top };
        w = full.right - full.left;
        h = full.bottom - full.top;
        p->dpi = f.dpi;
        SizeBuild(p, w, h);
        PanelMove(p, at.x, at.y);
    }
    p->monitor = m;
    p->show = 1;   // it fades, but stays in its place
    const SIZE size = { p->box.right - p->box.left, p->box.bottom - p->box.top };
    const RECT box = LabelBox(r, size, f.rc, f.dpi, g.bar.up && g.side < 0);
    if (box.left != p->box.left || box.top != p->box.top) PanelMove(p, box.left, box.top);
}

static bool HasTip(const Item& it)
{
    return it.look != LOOK_ROW && it.look != LOOK_SPECTRUM && it.look != LOOK_HUE && it.look != LOOK_SLIDER;
}

static void PlaceTip()
{
    // The item under the pointer, or the one the keyboard is on.
    const int on = g.focusId ? g.focusOn : g.hotOn, id = g.focusId ? g.focusId : g.hotId;
    const Panel* q = PanelOf(on);
    const Item* it = q && id && !g.downId && q->up && (on == ON_FLYOUT || !g.fly.p.up) ? PanelFind(q, id) : nullptr;
    if (it && !HasTip(*it)) it = nullptr;
    Panel* p = &g.tip;
    if (!it) {
        p->up = false;
        g.tipOn = ON_NONE;
        g.tipId = 0;
        g.tipDue = 0;
        return;
    }
    if (on != g.tipOn || id != g.tipId) {   // the first one waits; along the bar they follow at once
        UINT wait = 400;
        SystemParametersInfoW(SPI_GETMOUSEHOVERTIME, 0, &wait, 0);
        g.tipDue = p->up || g.focusId ? g.now : g.now + wait;
        p->up = false;
        g.tipOn = on;
        g.tipId = id;
    }
    if (p->up || !g.tipDue || g.now < g.tipDue) return;
    const MonitorFrame& f = g.frames[q->monitor];
    p->up = true;
    p->monitor = q->monitor;
    p->dpi = f.dpi;
    p->show = 1;
    TipBuild(p, *it);
    const int w = p->box.right, h = p->box.bottom, gap = Px(8, f.dpi), edge = Px(4, f.dpi);
    const int below = q->box.bottom + gap, above = (on == ON_FLYOUT ? it->r.top : q->box.top) - gap - h;
    const bool down = on == ON_CAPTURE || (on == ON_EDIT && g.side == 1 && below + h + edge <= f.rc.bottom);
    PanelMove(p, Limit((it->r.left + it->r.right - w) / 2, f.rc.left + edge, f.rc.right - edge - w),
              Limit(down ? below : above, f.rc.top + edge, f.rc.bottom - edge - h));
}

// The keyboard focus follows when its item goes away.
static void KeepFocus()
{
    if (!g.focusId) return;
    const Panel* p = PanelOf(g.focusOn);
    if (p->up && PanelFind(p, g.focusId)) return;
    const int on = g.fly.p.up ? ON_FLYOUT : g.bar.up ? ON_EDIT : g.capture.up ? ON_CAPTURE : ON_NONE;
    int id = UI_NONE;
    if (const Panel* q = PanelOf(on)) {
        if (g.focusOn == ON_FLYOUT && PanelFind(q, g.fly.opener)) id = g.fly.opener;
        for (int i = 0; !id && i < q->count; i++)
            if (ItemFocusable(q->items[i])) id = q->items[i].id;
    }
    SetFocusItem(on, id);
}

static void Targets()
{
    const UiState ui = Ui();
    const bool changed = memcmp(&ui, &g.ui, sizeof(ui)) != 0, copied = ui.copied && !g.ui.copied;
    g.ui = ui;

    RECT r = {};
    const bool shown = Highlight(&r);
    if (!shown) {
        g.glideT = 1;
        SetRectEmpty(&g.glideTo);
    } else if (!EqualRect(&r, &g.glideTo)) {   // only a highlight glides; a selection is under the pointer
        const bool glides = g.view.shown && !g.hasSel && !g.dragging;
        g.glideFrom = g.view.rc;
        g.glideTo = r;
        g.glideT = glides ? 0.f : 1.f;
    }
    if (!Finished()) g.grip = 0;
    if (!EqualRect(&g.sel, &g.seenSel)) {   // a blur reads only inside the selection, so its pixels change too
        for (int i = 0; i < g.doc.count; i++)
            if (g.doc.shapes[i].tool == TOOL_BLUR) DirtyRect(g.doc.shapes[i].bounds);
        g.seenSel = g.sel;
    }
    if (g.typed.text && g.now >= g.caretDue && GetCaretBlinkTime() != INFINITE) {
        g.caretOn = !g.caretOn;
        g.caretDue = g.now + GetCaretBlinkTime();
        DirtyRect(g.typed.caretRect(g.typed.caret), g.typedIndex < 0 ? g.doc.count : g.typedIndex);
    }

    PlaceCapture(changed);
    PlaceBar(changed);
    PlaceFlyout(changed);
    PlaceLabel();
    KeepFocus();
    const Item* it;
    g.hotOn = BarAt(g.cursor, &it);
    g.hotId = it && !it->off && !g.pressed && (g.grab == GRAB_NONE || g.grab == GRAB_ITEM) ? it->id : UI_NONE;
    if (g.downId && (g.hotOn != g.downOn || g.hotId != g.downId)) g.hotId = UI_NONE;   // nothing else lights up during a press
    PlaceTip();
    if (copied) Notify(EVENT_OBJECT_NAMECHANGE, ON_EDIT, UI_COPY);
}

// Moves v toward to; length ms is the way from 0 to 1. True while it is not there.
static bool Step(float* v, float to, float ms, float length)
{
    const float by = g_look.animations ? ms / length : 1;
    if (*v < to) *v = *v + by < to ? *v + by : to;
    else if (*v > to) *v = *v - by > to ? *v - by : to;
    return *v != to;
}

static bool Animate(float ms)
{
    bool more = false;
    for (int i = 0; i < g.count; i++) {
        OverlayWindow& w = g.win[i];
        if (!w.shown || w.fade == 1) continue;
        more |= Step(&w.fade, 1, ms, kMove);
        Opacity(&w, w.fade);
    }
    for (Panel* p : kPanels) {
        more |= Step(&p->alpha, p->up ? 1.f : 0.f, ms, kFade);
        if (p->up) more |= Step(&p->show, 1, ms, kMove);
        else if (p->alpha <= 0) p->show = 0;
    }
    for (int on = ON_CAPTURE; on <= ON_FLYOUT; on++) {
        Panel* p = PanelOf(on);
        for (int i = 0; p->alpha > 0 && i < p->count; i++) {
            Item& it = p->items[i];
            const float hot = it.hot, down = it.down;
            const bool over = it.id && on == g.hotOn && it.id == g.hotId;
            more |= Step(&it.hot, over || (g.grab == GRAB_ITEM && it.id == g.downId) ? 1.f : 0.f, ms, kFade);
            more |= Step(&it.down, over && it.id == g.downId ? 1.f : 0.f, ms, kFade);
            if (it.hot != hot || it.down != down) p->stale = true;
        }
    }
    more |= Step(&g.pillT, 1, ms, kMove);
    const float pill = g.pillFrom + (g.pillTo - g.pillFrom) * EaseMove(g.pillT);
    if (pill != g.capture.pill) {
        g.capture.pill = pill;
        g.capture.stale = true;
    }
    more |= Step(&g.glideT, 1, ms, kMove);
    if (Finished()) more |= Step(&g.grip, 1, ms, kMove);
    return more;
}

// ms: how much time passed for things that move. True while something still does.
static bool Tick(float ms)
{
    if (g.done) return false;
    Targets();
    const bool more = Animate(ms);
    Refresh();
    return more;
}

// ms until something is due without input, INFINITE for nothing.
static DWORD UntilDue()
{
    double due = 0;
    auto at = [&](double t) {
        if (t > 0 && (!due || t < due)) due = t;
    };
    if (!g.tip.up) at(g.tipDue);
    if (g.typed.text && GetCaretBlinkTime() != INFINITE) at(g.caretDue);
    if (g.now < g.copiedUntil) at(g.copiedUntil);
    return !due ? INFINITE : due <= g.now ? 0 : (DWORD)(due - g.now) + 1;
}

// ---- input ----

static void SetCorner(POINT p)
{
    g.corner = p;
    g.sel.left = p.x < g.anchor.x ? p.x : g.anchor.x;
    g.sel.top = p.y < g.anchor.y ? p.y : g.anchor.y;
    g.sel.right = (p.x > g.anchor.x ? p.x : g.anchor.x) + 1;   // both end pixels are inside
    g.sel.bottom = (p.y > g.anchor.y ? p.y : g.anchor.y) + 1;
}

// The new selection while handle g.handle is dragged to p. The opposite edges stay put; the
// rectangle flips when the cursor crosses them.
static void ResizeSelection(POINT p)
{
    static const bool kL[8] = { 1, 0, 0, 0, 0, 0, 1, 1 }, kR[8] = { 0, 0, 1, 1, 1, 0, 0, 0 };
    static const bool kT[8] = { 1, 1, 1, 0, 0, 0, 0, 0 }, kB[8] = { 0, 0, 0, 0, 1, 1, 1, 0 };
    const RECT &f = g.fixedSel, &b = g.bounds;
    int x0 = f.left, x1 = f.right - 1, y0 = f.top, y1 = f.bottom - 1;
    int h = g.handle;
    // Handles sit one pixel outside the selection; the edge pixel is one step inward.
    int hx = p.x - g.grabDelta.x, hy = p.y - g.grabDelta.y;
    // The pointer can be up to a grip's reach away from the edge. Where it can go no further, the edge meets it.
    if (MonitorIndexAt(POINT{ p.x - 1, p.y }) < 0) hx = p.x - 1;
    if (MonitorIndexAt(POINT{ p.x + 1, p.y }) < 0) hx = p.x + 1;
    if (MonitorIndexAt(POINT{ p.x, p.y - 1 }) < 0) hy = p.y - 1;
    if (MonitorIndexAt(POINT{ p.x, p.y + 1 }) < 0) hy = p.y + 1;
    if (kL[h]) x0 = Limit(hx + 1, b.left, b.right - 1);
    if (kR[h]) x1 = Limit(hx - 1, b.left, b.right - 1);
    if (kT[h]) y0 = Limit(hy + 1, b.top, b.bottom - 1);
    if (kB[h]) y1 = Limit(hy - 1, b.top, b.bottom - 1);
    SetRect(&g.sel, x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, (x0 > x1 ? x0 : x1) + 1, (y0 > y1 ? y0 : y1) + 1);
}

static void MoveSelection(POINT p)
{
    const RECT &f = g.fixedSel, &b = g.bounds;
    g.sel = f;
    OffsetRect(&g.sel, Limit(p.x - g.last.x, b.left - f.left, b.right - f.right), Limit(p.y - g.last.y, b.top - f.top, b.bottom - f.bottom));
}

// Arrow keys: moves the selection, or with resize its right and bottom edges. Stops at the
// desktop's edges and at one pixel.
static void NudgeSelection(int dx, int dy, bool resize)
{
    RECT& r = g.sel;
    const RECT& b = g.bounds;
    if (resize) {
        r.right = Limit(r.right + dx, r.left + 1, b.right);
        r.bottom = Limit(r.bottom + dy, r.top + 1, b.bottom);
    } else {
        OffsetRect(&r, Limit(dx, b.left - r.left, b.right - r.right), Limit(dy, b.top - r.top, b.bottom - r.bottom));
    }
    g.mode = MODE_REGION;   // as after a handle drag
}

// Scales a pen stroke or a text from g.before, the corner opposite the dragged one staying put.
static void ScaleShape(Shape* sh, POINT p)
{
    const bool text = sh->tool == TOOL_TEXT;
    const int opposite = (g.handle + 2) % 4;
    POINT box[4], c[4];
    ShapeCorners(ShapeBox(g.before), box);
    ShapeCorners(text ? ShapeBox(g.before) : InflatedBox(g.before.pts, g.before.count, 0), c);
    const POINT from = c[g.handle], fix = c[opposite];
    const float w = (float)(from.x - fix.x), h = (float)(from.y - fix.y);
    const float sx = w ? 1 + (p.x - box[g.handle].x) / w : 1, sy = h ? 1 + (p.y - box[g.handle].y) / h : 1;
    if (!text) {
        for (int i = 0; i < sh->count; i++) {
            sh->pts[i].x = fix.x + (LONG)floorf((g.before.pts[i].x - fix.x) * sx + .5f);
            sh->pts[i].y = fix.y + (LONG)floorf((g.before.pts[i].y - fix.y) * sy + .5f);
        }
        ShapeUpdate(sh);
        return;
    }
    const UINT dpi = DpiAt(g.before.pts[0]);
    sh->fontPx = Limit((int)(g.before.fontPx * (sx > sy ? sx : sy) + .5f), Px(6, dpi), Px(200, dpi));
    ShapeUpdate(sh);
    ShapeCorners(ShapeBox(*sh), c);
    ShapeOffset(sh, fix.x - c[opposite].x, fix.y - c[opposite].y);
}

static void EditText(int i, POINT p)
{
    Unpick();
    ShapeFree(&g.before);
    if (!ShapeCopy(&g.before, &g.doc.shapes[i])) return;
    AdoptStyle(&g.doc.shapes[i]);
    OpenText(&g.doc.shapes[i], i);
    g.typed.select(g.typed.hit(p), g.typed.hit(p));
}

// A press inside a finished selection: draw, type, or pick a shape.
static void AnnotateDown(POINT p)
{
    if (g.tool == TOOL_SELECT) {
        const int h = ShapeHandleAt(p), i = h >= 0 ? g.picked : ShapeAt(p);
        Pick(i);
        g.last = p;
        if (i < 0) {   // an empty spot moves the selection
            g.grab = GRAB_SELECTION;
            g.fixedSel = g.sel;
            return;
        }
        ShapeFree(&g.before);
        if (!ShapeCopy(&g.before, &g.doc.shapes[i])) return;
        g.grab = h >= 0 ? GRAB_SHAPE_HANDLE : GRAB_MOVE;
        g.handle = h;
        return;
    }
    if (g.tool == TOOL_TEXT) {
        const int i = TextAt(p);
        if (i >= 0) {
            EditText(i, p);
            g.grab = GRAB_TEXT;
            return;
        }
    }
    const ITool* t = ToolById(g.tool);
    if (!t) return;
    Unpick();
    ShapeFree(&g.live);
    g.live.tool = g.tool;
    g.live.color = CurrentColor();
    g.live.width = StrokeWidth(p);
    g.live.fontPx = FontPx(p);
    lstrcpynW(g.live.face, g.text.face, LF_FACESIZE);
    g.live.bold = g.text.bold;
    g.live.italic = g.text.italic;
    g.live.underline = g.text.underline;
    g.live.filled = g.s->rectangleFilled;
    if (g.tool == TOOL_BLUR) {   // width is the block size or radius, scaled like the stroke widths
        g.live.width = Px(g.s->blurStrength, DpiAt(p));
        if (g.live.width < 1) g.live.width = 1;
        g.live.effect = g.s->blurMode;
    }
    t->Begin(&g.live, p);
    ShapeUpdate(&g.live);
    g.liveActive = g.live.count > 0;
    if (!g.liveActive) return;   // out of memory
    DirtyShape(&g.live);
    if (t->TakesText()) OpenText(&g.live, -1);
    else g.grab = GRAB_DRAW;
}

static void GrabMove(POINT p)
{
    if (g.grab == GRAB_ITEM) {
        DragItem(g.downId, p);
    } else if (g.grab == GRAB_HANDLE) {
        ResizeSelection(p);
    } else if (g.grab == GRAB_SELECTION) {
        MoveSelection(p);
    } else if (g.grab == GRAB_TEXT) {
        const int at = g.typed.hit(p);
        if (at == g.typed.caret) return;
        g.typed.select(g.typed.anchor, at);
        CaretMoved();
    } else if (g.grab == GRAB_DRAW) {
        const ITool* t = ToolById(g.live.tool);
        bool square = g.live.tool == TOOL_RECTANGLE;
        if ((square || g.live.tool == TOOL_ARROW) && Down(VK_SHIFT)) p = SnapPoint(g.live.pts[0], p, square);
        if (g.live.tool == TOOL_PEN) {
            t->Drag(&g.live, p);
            ShapeUpdate(&g.live);
            DirtyRect(PenTail(&g.live), g.doc.count);   // a stroke only grows at its end
        } else {
            DirtyShape(&g.live);
            t->Drag(&g.live, p);
            ShapeUpdate(&g.live);
            DirtyShape(&g.live);
        }
    } else if (g.grab == GRAB_MOVE || g.grab == GRAB_SHAPE_HANDLE) {
        Shape* sh = &g.doc.shapes[g.picked];
        if (p.x == g.last.x && p.y == g.last.y) return;
        DirtyShape(sh);
        if (g.grab == GRAB_MOVE) {
            ShapeOffset(sh, p.x - g.last.x, p.y - g.last.y);
        } else if (POINT own[kMaxHandles]; ToolById(sh->tool)->Handles(sh, own)) {
            ToolById(sh->tool)->MoveHandle(sh, g.handle, p);
            ShapeUpdate(sh);
        } else {
            ScaleShape(sh, p);
        }
        g.last = p;
        DirtyShape(sh);
    }
}

static bool SameShape(const Shape* a, const Shape* b)
{
    return a->count == b->count && !memcmp(a->pts, b->pts, a->count * sizeof(POINT)) && a->color == b->color &&
           a->width == b->width && a->fontPx == b->fontPx;
}

static void LogDrag()
{
    if (g.dragPaints > 1)
        LogDebug(L"drag: %d frames in %d ms, longest gap %d ms", g.dragPaints, (int)(g.dragLast - g.dragStart), (int)(g.dragGap + .5));
}

static void GrabUp(POINT p)
{
    const int grab = g.grab;
    GrabMove(p);
    g.grab = GRAB_NONE;
    if (grab == GRAB_HANDLE) {
        // A resized window or monitor selection is a region now ({mode} in file names).
        if (!EqualRect(&g.sel, &g.fixedSel)) g.mode = MODE_REGION;
    } else if (grab == GRAB_SELECTION) {
        if (!EqualRect(&g.sel, &g.fixedSel)) g.mode = MODE_REGION;
    } else if (grab == GRAB_DRAW) {
        const ITool* t = ToolById(g.live.tool);
        DirtyShape(&g.live);
        bool keep = t->End(&g.live);
        ShapeUpdate(&g.live);
        DirtyShape(&g.live);
        g.liveActive = false;
        if (!keep) ShapeFree(&g.live);
        else if (!DocAdd(&g.doc, &g.live)) LogError(L"out of memory, shape dropped");
    } else if (grab == GRAB_MOVE || grab == GRAB_SHAPE_HANDLE || (grab == GRAB_ITEM && g.record)) {
        g.record = false;
        if (SameShape(&g.doc.shapes[g.picked], &g.before)) ShapeFree(&g.before);
        else DocModify(&g.doc, g.picked, &g.before);
        AdoptStyle(&g.doc.shapes[g.picked]);
    }
    g.downId = UI_NONE;
    LogDrag();
}

// A press on a bar. Its buttons act when the button comes up on them again, sliders at once.
static void BarDown(int on, const Item* it, POINT p)
{
    if (on == ON_FLYOUT) {
        const RECT t = ListThumb(&g.fly);
        if (!it && !IsRectEmpty(&t) && p.x >= t.left) {
            if (!PtInRect(&t, p)) g.grabDelta.y = (t.bottom - t.top) / 2;   // the thumb jumps to the pointer
            else g.grabDelta.y = p.y - t.top;
            g.grab = GRAB_ITEM;
            g.downId = UI_THUMB;
            DragItem(UI_THUMB, p);
            return;
        }
    }
    if (!it || it->off) return;
    g.downOn = on;
    g.downId = it->id;
    if (it->look != LOOK_SPECTRUM && it->look != LOOK_HUE && it->look != LOOK_SLIDER) return;
    g.grab = GRAB_ITEM;
    ShapeFree(&g.before);
    g.record = !g.typed.text && g.picked >= 0 && ShapeCopy(&g.before, &g.doc.shapes[g.picked]);
    DragItem(it->id, p);
}

static void OnMouseDown(POINT p, bool twice)
{
    g.cursor = p;
    g.pick = -1;
    g.dragPaints = 0;
    g.dragStart = g.now;
    g.dragGap = 0;
    SetFocusItem(ON_NONE, UI_NONE);
    const Item* it;
    const int on = BarAt(p, &it);
    if (on != ON_NONE) {   // a bar's own padding swallows the click too
        if (on != ON_FLYOUT && g.fly.p.up && !(it && it->id == g.fly.opener)) CloseFlyout();
        BarDown(on, it, p);
        return;
    }
    if (g.fly.p.up) {   // a click outside an open menu only closes it
        CloseFlyout();
        return;
    }
    if (g.typed.text) {
        RECT box = ShapeBox(*g.typed.text);
        InflateRect(&box, Px(4, DpiAt(p)), Px(4, DpiAt(p)));
        if (PtInRect(&box, p)) {
            const int at = g.typed.hit(p);
            if (twice) g.typed.selectWord(at);
            else g.typed.select(Down(VK_SHIFT) ? g.typed.anchor : at, at);
            if (!twice) g.grab = GRAB_TEXT;
            CaretMoved();
        } else {   // a click anywhere else finishes the text
            CommitText();
        }
        return;
    }
    const int h = SelHandleAt(p);
    if (h >= 0) {
        Unpick();
        g.grab = GRAB_HANDLE;
        g.handle = h;
        g.fixedSel = g.sel;
        POINT hp = HandlePoint(g.sel, h);
        g.grabDelta = POINT{ p.x - hp.x, p.y - hp.y };
        return;
    }
    if (Finished() && PtInRect(&g.sel, p)) {
        if (twice && g.tool == TOOL_SELECT) {   // a text opens; an empty spot confirms
            const int i = ShapeAt(p);
            if (i < 0) {
                Finish(OVERLAY_CONFIRM);
                return;
            }
            if (g.doc.shapes[i].tool == TOOL_TEXT) {
                EditText(i, p);
                g.typed.selectWord(g.typed.caret);
                return;
            }
        }
        AnnotateDown(p);
        return;
    }
    Unpick();
    g.pressed = true;
    g.dragging = false;
    g.anchor = p;
    if (g.mode == MODE_REGION) {   // region shows the selection from the first pixel
        g.hasSel = false;
        g.dragging = true;
        SetCorner(p);
    }
}

static bool Moved(POINT p) { return abs(p.x - g.anchor.x) > kDragThreshold || abs(p.y - g.anchor.y) > kDragThreshold; }

static void OnMouseMove(POINT p)
{
    if (p.x != g.cursor.x || p.y != g.cursor.y) g.pick = -1;
    g.cursor = p;
    if (g.grab != GRAB_NONE) {
        GrabMove(p);
    } else if (g.dragging) {
        SetCorner(p);
    } else if (g.pressed && Moved(p)) {   // a drag in Window or Full screen mode selects a region instead
        g.mode = MODE_REGION;
        g.hasSel = false;
        g.dragging = true;
        SetCorner(p);
    }
}

static void OnMouseUp(POINT p)
{
    g.cursor = p;
    if (g.grab != GRAB_NONE) {
        GrabUp(p);
        return;
    }
    if (g.downId) {
        const Item* it;
        const bool same = BarAt(p, &it) == g.downOn && it && it->id == g.downId;
        const int id = g.downId;
        g.downId = UI_NONE;
        if (same) Press(id);
        return;
    }
    if (!g.pressed) return;
    const bool wasDrag = g.dragging;
    g.pressed = g.dragging = false;
    if (wasDrag) {
        SetCorner(p);
        g.hasSel = Moved(p);
        LogDrag();
        return;
    }
    RECT r;
    g.hasSel = false;
    if (Highlight(&r)) SelectRect(r);
}

// ---- keyboard ----

// To the next item: in the open menu, else in the bar.
static void MoveFocus(int dir)
{
    const int on = g.fly.p.up ? ON_FLYOUT : g.bar.up ? ON_EDIT : ON_CAPTURE;
    const Panel* p = PanelOf(on);
    if (!p->up) return;
    int i = dir > 0 ? -1 : p->count;
    for (int k = 0; g.focusOn == on && k < p->count; k++)
        if (p->items[k].id == g.focusId) i = k;
    for (int n = 0; n < p->count; n++) {
        i = (i + dir + p->count) % p->count;
        if (!ItemFocusable(p->items[i])) continue;
        SetFocusItem(on, p->items[i].id);
        return;
    }
}

static void FocusRow(int row)
{
    row = Limit(row, 0, g.fly.total - 1);
    ListReveal(&g.fly, row);
    g.flyNew = true;
    Targets();   // the row must be there before it can have the focus
    SetFocusItem(ON_FLYOUT, UI_ROW + row);
}

static int CurrentRow()
{
    if (g.focusOn == ON_FLYOUT && g.focusId >= UI_ROW) return g.focusId - UI_ROW;
    const Panel& p = g.fly.p;
    for (int i = 0; i < p.count; i++)
        if (p.items[i].on) return p.items[i].id - UI_ROW;
    return g.fly.first;
}

// Arrow keys on a slider or the color field.
static void Nudge(int id, int dx, int dy)
{
    Flyout& f = g.fly;
    if (id == UI_WIDTH) {
        SetWidth(g.widthPx + dx + dy);
        return;
    }
    if (id == UI_HUE) {
        f.hue = Limit((int)f.hue + 4 * (dx + dy), 0, 359) + 0.f;
    } else {
        f.sat = Unit(f.sat + dx * .02f, 0, 1);
        f.val = Unit(f.val + dy * .02f, 0, 1);
    }
    TakeCustomColor();
    Restyle([](Shape* sh) { ApplyStyle(sh, true, false); });
}

// Keys for the bars. False: the key is not for them.
static bool BarKey(WPARAM vk)
{
    if (vk == VK_TAB) {
        MoveFocus(Down(VK_SHIFT) ? -1 : 1);
        return true;
    }
    const Item* it = Focused();
    if (!g.fly.p.up && !it) return false;
    const int dx = vk == VK_RIGHT ? 1 : vk == VK_LEFT ? -1 : 0, dy = vk == VK_UP ? 1 : vk == VK_DOWN ? -1 : 0;
    if (ListOpen()) {
        const int row = CurrentRow(), page = g.fly.rows;
        if (dy) FocusRow(g.focusOn == ON_FLYOUT ? row - dy : row);
        else if (vk == VK_PRIOR || vk == VK_NEXT) FocusRow(row + (vk == VK_NEXT ? page : -page));
        else if (vk == VK_HOME || vk == VK_END) FocusRow(vk == VK_END ? g.fly.total : 0);
        if (dy || (vk >= VK_PRIOR && vk <= VK_HOME)) return true;
    }
    if (it && (dx || dy) && (it->look == LOOK_SLIDER || it->look == LOOK_HUE || it->look == LOOK_SPECTRUM)) {
        const int id = it->id;
        Nudge(id, dx, dy);
        Notify(EVENT_OBJECT_VALUECHANGE, g.focusOn, id);
        return true;
    }
    if (it && vk == VK_DOWN && it->opens && !g.fly.p.up) {
        Press(it->id);
        return true;
    }
    if (dx || dy) {
        MoveFocus(dx > 0 || dy < 0 ? 1 : -1);
        return true;
    }
    if (it && (vk == VK_RETURN || (vk == VK_SPACE && !ListOpen()))) {
        const int id = it->id;
        const bool opens = it->opens;
        if (ItemFocusable(*it)) Press(id);
        if (opens && g.fly.p.up && !g.done) {   // on into the menu that opened
            Targets();
            if (ListOpen()) FocusRow(CurrentRow());
            else MoveFocus(1);
        }
        return true;
    }
    return false;
}

static bool CopyText(HWND hwnd)
{
    const SIZE_T n = (SIZE_T)(g.typed.to() - g.typed.from());
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (2 * n + 1) * sizeof(wchar_t));
    wchar_t* out = mem ? (wchar_t*)GlobalLock(mem) : nullptr;
    if (!out) {
        if (mem) GlobalFree(mem);
        return false;
    }
    for (const wchar_t *t = g.typed.text->text + g.typed.from(), *end = t + n; t < end; t++) {
        if (*t == L'\n') *out++ = L'\r';
        *out++ = *t;
    }
    *out = 0;
    GlobalUnlock(mem);
    bool ok = false;
    if (OpenClipboard(hwnd)) {
        ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem);
        CloseClipboard();
    }
    if (!ok) GlobalFree(mem);
    return ok;
}

static void PasteText(HWND hwnd)
{
    const int kMost = 4000;   // characters of one paste; a screenshot holds no more
    if (!OpenClipboard(hwnd)) return;
    HANDLE mem = GetClipboardData(CF_UNICODETEXT);
    const wchar_t* t = mem ? (const wchar_t*)GlobalLock(mem) : nullptr;
    if (t) {
        const SIZE_T cap = GlobalSize(mem) / sizeof(wchar_t);
        static wchar_t clean[kMost];
        int n = 0;
        for (SIZE_T i = 0; i < cap && t[i] && n < kMost; i++) {
            if (t[i] == L'\r') continue;
            clean[n++] = t[i] >= 0x20 || t[i] == L'\n' ? t[i] : L' ';
        }
        GlobalUnlock(mem);
        g.typed.insert(clean, n);
    }
    CloseClipboard();
}

// Keys of the text being typed. False: the key is not for it.
static bool TextKey(HWND hwnd, WPARAM vk, bool ctrl, bool shift)
{
    TextEdit& t = g.typed;
    DirtyShape(t.text);
    int move = -1;
    switch (vk) {
    case VK_LEFT: move = ctrl ? TEXT_WORD_LEFT : TEXT_LEFT; break;
    case VK_RIGHT: move = ctrl ? TEXT_WORD_RIGHT : TEXT_RIGHT; break;
    case VK_UP: move = TEXT_UP; break;
    case VK_DOWN: move = TEXT_DOWN; break;
    case VK_HOME: move = ctrl ? TEXT_TOP : TEXT_HOME; break;
    case VK_END: move = ctrl ? TEXT_BOTTOM : TEXT_END; break;
    case VK_BACK: t.erase(-1, ctrl); break;
    case VK_DELETE:
        if (shift && t.selected()) CopyText(hwnd);
        t.erase(1, ctrl);
        break;
    case VK_INSERT:
        if (ctrl && t.selected()) CopyText(hwnd);
        else if (shift) PasteText(hwnd);
        break;
    default:
        if (!ctrl) return false;
        if (vk == 'A') t.select(0, t.text->len);
        else if (vk == 'V') PasteText(hwnd);
        else if ((vk == 'C' || vk == 'X') && t.selected()) {
            if (CopyText(hwnd) && vk == 'X') t.erase(1, false);
        } else if (vk == 'Z' || vk == 'Y') t.undo(vk == 'Y' || shift);
        else return false;
    }
    if (move >= 0) t.move((TextMove)move, shift);
    ShapeUpdate(t.text);
    CaretMoved();
    return true;
}

// Letters typed into an open list go to the first row that starts with them.
static void TypeAhead(wchar_t ch)
{
    if (g.now - g.typeTime > 1000) g.typeLen = 0;
    g.typeTime = g.now;
    if (ch < 0x20 || ch == 0x7F || g.typeLen >= LF_FACESIZE - 1) return;
    g.typeAhead[g.typeLen++] = ch;
    g.typeAhead[g.typeLen] = 0;
    const int row = ListFind(&g.fly, g.typeAhead);
    if (row >= 0) FocusRow(row);
}

static void OnChar(wchar_t ch)
{
    if (ListOpen()) {
        TypeAhead(ch);
        return;
    }
    if (!g.typed.text || g.focusId || g.grab != GRAB_NONE) return;
    if (ch == L'\r' && !Down(VK_SHIFT)) {
        CommitText();
        return;
    }
    if (ch == L'\r') ch = L'\n';
    else if (ch < 0x20 || ch == 0x7F) return;
    DirtyShape(g.typed.text);
    g.typed.insert(&ch, 1);
    ShapeUpdate(g.typed.text);
    CaretMoved();
}

// Arrow keys before anything is selected. Region: a selection to start from. Window: the next window.
static void KeyboardSelect(int dir)
{
    if (g.mode == MODE_WINDOW) {
        RECT now;
        int i = g.pick;
        if (i < 0) i = Highlight(&now) ? WindowsHitTest(g.windows, g.windowCount, g.cursor) : dir > 0 ? -1 : g.windowCount;
        if (g.windowCount > 0) g.pick = (i + dir + g.windowCount) % g.windowCount;
    } else if (g.mode == MODE_REGION) {
        const RECT& m = g.frames[Limit(MonitorIndexAt(g.cursor), 0, g.count - 1)].rc;
        const int w = (m.right - m.left) / 4, h = (m.bottom - m.top) / 4;
        SelectRect(RECT{ m.left + w, m.top + h, m.right - w, m.bottom - h });
    }
}

static void Escape()
{
    if (g.fly.p.up && g.grab == GRAB_NONE) CloseFlyout();
    else if (g.typed.text && g.focusId) SetFocusItem(ON_NONE, UI_NONE);   // back to typing
    else if (g.typed.text) DiscardLive();
    else Finish(OVERLAY_CANCEL);
}

static void OnKey(HWND hwnd, WPARAM vk)
{
    const bool ctrl = Down(VK_CONTROL) && !Down(VK_MENU), shift = Down(VK_SHIFT);   // Alt Gr types characters
    g.ateKey = true;
    if (vk == VK_ESCAPE) {
        Escape();
        return;
    }
    if (g.grab != GRAB_NONE) return;   // mid-drag only Esc counts
    if (BarKey(vk)) return;
    const bool textBar = Finished() && Ui().inkFor == TOOL_TEXT;
    if (ctrl && !shift && textBar && (vk == 'B' || vk == 'I' || vk == 'U')) {
        const bool open = g.fly.p.up;
        Press(vk == 'B' ? UI_BOLD : vk == 'I' ? UI_ITALIC : UI_UNDERLINE);
        g.fly.p.up = open;
        return;
    }
    if (g.typed.text) {
        if (TextKey(hwnd, vk, ctrl, shift)) return;
        if (!ctrl || (vk != 'C' && vk != 'S')) {
            g.ateKey = false;   // it arrives as WM_CHAR
            return;
        }
        CommitText();   // the copied or saved picture has the text in it
    }
    const int dx = vk == VK_LEFT ? -1 : vk == VK_RIGHT, dy = vk == VK_UP ? -1 : vk == VK_DOWN;
    if (g.pressed) {
        return;
    } else if (ctrl && vk == 'C') {
        if (Finished()) Act(OVERLAY_COPY);   // Finish from the keyboard; Enter does not finish
    } else if (ctrl && vk == 'S') {
        if (Finished()) Act(shift ? OVERLAY_SAVE_AS : OVERLAY_SAVE);
    } else if (ctrl && (vk == 'Y' || vk == 'Z')) {
        Undo(vk == 'Y' || shift);
    } else if ((vk == VK_DELETE || vk == VK_BACK) && Finished()) {
        const int i = g.picked;
        Unpick();
        if (i >= 0) DocDelete(&g.doc, i);
        else if (vk == VK_DELETE) ClearSelection();
    } else if (dx || dy) {
        const int by = ctrl ? 10 : 1;
        if (Finished()) NudgeSelection(dx * by, dy * by, shift);
        else KeyboardSelect(dx + dy);
    } else if (ctrl) {
        return;
    } else if (vk == VK_RETURN) {
        RECT r;
        if (!Finished() && Highlight(&r)) SelectRect(r);
    } else if (vk >= '1' && vk <= (WPARAM)('1' + g.s->paletteCount)) {   // the last digit is the custom color
        SetColor((int)(vk - '1'));
    } else if (vk == 'R' || vk == 'W' || vk == 'F') {
        Press(vk == 'R' ? UI_REGION : vk == 'W' ? UI_WINDOW : UI_FULL);
    } else {
        int tool = vk == 'V' ? TOOL_SELECT : -1;
        for (int i = 0; i < ToolCount() && tool < 0; i++)
            if ((WPARAM)ToolAt(i)->Key() == vk) tool = ToolAt(i)->Id();
        if (tool >= 0) SetTool(tool);
        else g.ateKey = false;
    }
}

static void OnWheel(int delta)
{
    g.wheel += delta;   // a precise touchpad sends parts of a notch
    const int notches = g.wheel / WHEEL_DELTA;
    g.wheel -= notches * WHEEL_DELTA;
    if (!notches) return;
    if (ListOpen() && PtInRect(&g.fly.p.box, g.cursor)) {
        g.fly.first = Limit(g.fly.first - 3 * notches, 0, g.fly.total - g.fly.rows);
        g.flyNew = true;
        return;
    }
    if (!Finished()) return;
    if (Ui().inkFor == TOOL_TEXT) {   // the size list, step by step
        int size = g.text.size;
        for (int i = 0; i < abs(notches); i++) size = SizeStep(size, notches);
        if (size == g.text.size) return;
        g.text.size = size;
        RestyleText();
        return;
    }
    // 1 px steps up to 10, 2 px up to 20, 4 px above: the slider's range in about 25 notches.
    int w = g.widthPx;
    for (int i = 0; i < abs(notches); i++) {
        if (notches > 0) w += w < 10 ? 1 : w < 20 ? 2 : 4;
        else w -= w <= 10 ? 1 : w <= 20 ? 2 : 4;
    }
    SetWidth(w);
}

static void OnRightClick(POINT p)
{
    const Item* it;
    if (g.pressed || g.grab != GRAB_NONE || BarAt(p, &it)) return;
    if (g.fly.p.up) CloseFlyout();
    else if (g.typed.text) CommitText();
    else if (g.picked >= 0) Unpick();
    else if (g.hasSel) ClearSelection();
    else Finish(OVERLAY_CANCEL);
}

// ---- the pointer ----

// A white cross with a dark outline: Windows' own inverts what is under it and disappears on gray.
static HCURSOR MakeCross(UINT dpi)
{
    wchar_t own[MAX_PATH] = L"";
    DWORD size = sizeof(own);
    RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", L"Crosshair", RRF_RT_REG_SZ, nullptr, own, &size);
    const HCURSOR system = LoadCursorW(nullptr, IDC_CROSS);
    if (own[0]) return system;   // the user chose one
    const int base = Limit((int)LiteRegDword(L"Control Panel\\Cursors", L"CursorBaseSize", 32), 32, 256);
    const int scale = MulDiv(base, (int)dpi, 32), arm = MulDiv(11, scale, 96), w = MulDiv(1, scale, 96), n = 2 * arm + w + 2;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = n;
    bi.bmiHeader.biHeight = -n;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0), mask = CreateBitmap(n, n, 1, 1, nullptr);
    HCURSOR cross = nullptr;
    if (color && mask) {
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) {
                const int c = arm + 1;   // the cross' first row and column
                const bool line = (x >= c && x < c + w && y > 0 && y < n - 1) || (y >= c && y < c + w && x > 0 && x < n - 1);
                const bool edge = (x >= c - 1 && x <= c + w) || (y >= c - 1 && y <= c + w);
                ((DWORD*)bits)[y * n + x] = line ? 0xFFFFFFFF : edge ? 0xB0000000 : 0;
            }
        ICONINFO info = { FALSE, (DWORD)(arm + 1 + (w - 1) / 2), (DWORD)(arm + 1 + (w - 1) / 2), mask, color };
        cross = CreateIconIndirect(&info);
    }
    if (color) DeleteObject(color);
    if (mask) DeleteObject(mask);
    return cross ? cross : system;
}

static HCURSOR CursorFor(POINT p)
{
    const Item* it;
    LPCWSTR id = IDC_ARROW;
    bool cross = false;
    if (g.grab == GRAB_ITEM || g.downId || (g.grab == GRAB_NONE && !g.pressed && (BarAt(p, &it) || g.fly.p.up))) {
        id = IDC_ARROW;
    } else if (g.grab == GRAB_TEXT || (g.typed.text && PtInRect(&g.typed.text->bounds, p))) {
        id = IDC_IBEAM;
    } else if (g.grab == GRAB_MOVE || g.grab == GRAB_SELECTION) {
        id = IDC_SIZEALL;
    } else if (g.grab == GRAB_DRAW) {
        cross = true;
    } else if (const int h = g.grab == GRAB_HANDLE ? g.handle : g.grab ? -1 : SelHandleAt(p); h >= 0) {
        static const LPCWSTR kSize[4] = { IDC_SIZENWSE, IDC_SIZENS, IDC_SIZENESW, IDC_SIZEWE };
        id = kSize[h % 4];
    } else if (Finished() && PtInRect(&g.sel, p)) {
        const int k = g.tool == TOOL_SELECT ? g.grab == GRAB_SHAPE_HANDLE ? g.handle : ShapeHandleAt(p) : -1;
        if (k >= 0) id = g.doc.shapes[g.picked].tool == TOOL_ARROW ? IDC_CROSS : k % 2 ? IDC_SIZENESW : IDC_SIZENWSE;
        else if (g.tool == TOOL_SELECT) id = IDC_SIZEALL;
        else if (g.tool == TOOL_TEXT) id = IDC_IBEAM;
        else cross = true;
    } else {
        cross = g.mode == MODE_REGION || g.dragging;
    }
    if (!cross) return LoadCursorW(nullptr, id);
    const int m = Limit(MonitorIndexAt(p), 0, g.count - 1);
    if (!g.win[m].cross) g.win[m].cross = MakeCross(g.frames[m].dpi);
    return g.win[m].cross;
}

// ---- screen readers ----

long AccessCount(HWND hwnd)
{
    long n = 0;
    for (int on = ON_CAPTURE; on <= ON_FLYOUT; on++) {
        const Panel* p = PanelOf(on);
        for (int i = 0; p->up && !g.done && g.win[p->monitor].hwnd == hwnd && i < p->count; i++) n += p->items[i].id != 0;
    }
    return n;
}

static const Item* AccessItemAt(HWND hwnd, long child, int* on)
{
    for (*on = ON_CAPTURE; *on <= ON_FLYOUT; ++*on) {
        const Panel* p = PanelOf(*on);
        for (int i = 0; p->up && !g.done && g.win[p->monitor].hwnd == hwnd && i < p->count; i++)
            if (p->items[i].id && !--child) return &p->items[i];
    }
    return nullptr;
}

bool AccessGet(HWND hwnd, long child, AccessItem* out)
{
    int on;
    const Item* it = AccessItemAt(hwnd, child, &on);
    if (!it) return false;
    ZeroMemory(out, sizeof(*out));
    out->r = it->r;
    lstrcpynW(out->name, ItemName(*it), ARRAYSIZE(out->name));
    const bool slider = it->look == LOOK_SLIDER || it->look == LOOK_HUE || it->look == LOOK_SPECTRUM;
    const bool choice = (it->id >= UI_TOOL && it->id < UI_SCREEN) || it->id == UI_REGION || it->id == UI_WINDOW || it->id == UI_FULL;
    const bool toggle = it->id == UI_BOLD || it->id == UI_ITALIC || it->id == UI_UNDERLINE;
    out->role = slider ? ROLE_SYSTEM_SLIDER : it->id >= UI_ROW ? ROLE_SYSTEM_LISTITEM : it->look == LOOK_ROW ? ROLE_SYSTEM_MENUITEM
              : choice ? ROLE_SYSTEM_RADIOBUTTON : toggle ? ROLE_SYSTEM_CHECKBUTTON : it->look == LOOK_COMBO ? ROLE_SYSTEM_COMBOBOX
              : it->opens ? ROLE_SYSTEM_BUTTONMENU : ROLE_SYSTEM_PUSHBUTTON;
    if (it->look == LOOK_COMBO) lstrcpynW(out->value, it->text, ARRAYSIZE(out->value));
    else if (it->look == LOOK_SLIDER) lstrcpynW(out->value, it->keys, ARRAYSIZE(out->value));
    else if (it->look == LOOK_HUE) wsprintfW(out->value, L"%d", (int)g.fly.hue);
    else if (it->look == LOOK_SPECTRUM) wsprintfW(out->value, L"%d, %d", (int)(g.fly.sat * 100 + .5f), (int)(g.fly.val * 100 + .5f));
    else lstrcpynW(out->keys, it->keys, ARRAYSIZE(out->keys));
    out->state = STATE_SYSTEM_FOCUSABLE | (it->off ? STATE_SYSTEM_UNAVAILABLE : 0) | (it->opens ? STATE_SYSTEM_HASPOPUP : 0);
    if (it->on) out->state |= it->id >= UI_ROW ? STATE_SYSTEM_SELECTED : STATE_SYSTEM_CHECKED;
    return true;
}

long AccessFocus(HWND hwnd)
{
    int on;
    const Item* it;
    for (long c = 1; g.focusId && (it = AccessItemAt(hwnd, c, &on)) != nullptr; c++)
        if (on == g.focusOn && it->id == g.focusId) return c;
    return 0;
}

static const UINT WM_PRESS = WM_APP + 1;   // wParam: UI_*. A screen reader must not wait for a dialog to close

void AccessPress(HWND hwnd, long child)
{
    int on;
    const Item* it = AccessItemAt(hwnd, child, &on);
    if (it && !it->off) PostMessageW(hwnd, WM_PRESS, (WPARAM)it->id, 0);
}

// ---- windows ----

static OverlayWindow* FromHwnd(HWND hwnd)
{
    for (int i = 0; i < g.count; i++)
        if (g.win[i].hwnd == hwnd) return &g.win[i];
    return nullptr;
}

static BOOL CALLBACK SameMonitor(HMONITOR, HDC, LPRECT r, LPARAM left)
{
    for (int i = 0; i < g.count; i++)
        if (EqualRect(&g.frames[i].rc, r)) --*(int*)left;
    return TRUE;
}

// The pictures are safe, but the windows no longer fit: a finished selection is copied, not lost.
static void OnDisplayChange()
{
    int left = g.count;
    EnumDisplayMonitors(nullptr, nullptr, SameMonitor, (LPARAM)&left);
    if (!left && GetSystemMetrics(SM_CMONITORS) == g.count) return;   // a new color format or refresh rate
    LogError(L"the monitors changed during the capture");
    if (g.exporting) return;
    if (Finished()) {
        Finish(OVERLAY_CONFIRM);
        return;
    }
    Finish(OVERLAY_CANCEL);
    NotifyUser(L"No screenshot", L"The monitors changed during the capture.");
}

static void PlaceInputMethod(HWND hwnd)
{
    typedef HIMC(WINAPI* GetFn)(HWND);
    typedef BOOL(WINAPI* SetFn)(HIMC, LPCOMPOSITIONFORM);
    typedef BOOL(WINAPI* ReleaseFn)(HWND, HIMC);
    HMODULE dll = GetModuleHandleW(L"imm32.dll");
    GetFn get = dll ? (GetFn)(void*)GetProcAddress(dll, "ImmGetContext") : nullptr;
    SetFn set = dll ? (SetFn)(void*)GetProcAddress(dll, "ImmSetCompositionWindow") : nullptr;
    ReleaseFn release = dll ? (ReleaseFn)(void*)GetProcAddress(dll, "ImmReleaseContext") : nullptr;
    HIMC ime = get && set && release && g.typed.text ? get(hwnd) : nullptr;
    if (!ime) return;
    const RECT k = g.typed.caretRect(g.typed.caret);
    COMPOSITIONFORM f = { CFS_POINT, { k.left, k.top }, {} };
    ScreenToClient(hwnd, &f.ptCurrentPos);
    set(ime, &f);
    release(hwnd, ime);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    OverlayWindow* w = FromHwnd(hwnd);
    if (g.done && msg != WM_PAINT) return DefWindowProcW(hwnd, msg, wp, lp);
    POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };   // for the mouse messages that have a client position
    if (w) {
        p.x += w->frame->rc.left;
        p.y += w->frame->rc.top;
    }
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        if (w) Paint(w);
        else ValidateRect(hwnd, nullptr);
        return 0;
    case WM_GETOBJECT:
        if (const LRESULT r = w ? AccessObject(hwnd, wp, lp) : 0) return r;
        break;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && !g.exporting) {
            POINT at;
            if (GetCursorPos(&at)) SetCursor(CursorFor(at));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        SetCapture(hwnd);
        OnMouseDown(p, msg == WM_LBUTTONDBLCLK);
        return 0;
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP:
        // Clamp to the desktop so a drag past the edge stops at the last pixel.
        p.x = Limit(p.x, g.bounds.left, g.bounds.right - 1);
        p.y = Limit(p.y, g.bounds.top, g.bounds.bottom - 1);
        if (msg == WM_MOUSEMOVE) {
            OnMouseMove(p);
        } else {
            OnMouseUp(p);
            if (GetCapture() == hwnd) ReleaseCapture();
        }
        return 0;
    case WM_CAPTURECHANGED:
        // Capture taken away mid-press: a selection drag is dropped, a shape is finished.
        g.downId = g.grab == GRAB_ITEM ? g.downId : UI_NONE;
        if (g.grab != GRAB_NONE) GrabUp(g.cursor);
        else if (g.pressed) ClearSelection();
        return 0;
    case WM_RBUTTONUP:
        OnRightClick(p);
        return 0;
    case WM_MOUSEWHEEL:
        if (g.grab == GRAB_NONE && !g.pressed) OnWheel(GET_WHEEL_DELTA_WPARAM(wp));
        return 0;
    case WM_KEYDOWN:
        OnKey(hwnd, wp);
        return 0;
    case WM_CHAR:
        OnChar((wchar_t)wp);
        return 0;
    case WM_IME_STARTCOMPOSITION:
        PlaceInputMethod(hwnd);
        break;
    case WM_PRESS:
        Press((int)wp);
        return 0;
    case WM_DISPLAYCHANGE:
        OnDisplayChange();
        return 0;
    case WM_DPICHANGED:
        return 0;   // the window keeps its monitor rectangle in physical pixels
    case WM_CLOSE:
        Finish(OVERLAY_CANCEL);
        return 0;
    }
    if (LiteLookChanged(msg, wp, lp)) {
        LiteLookLoad(LITE_MODE_APP, &g_look);
        for (Panel* q : kPanels) q->stale = q->stalePlate = true;
        Invalidate(g.bounds);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---- lifetime ----

static void Cloak(HWND hwnd, BOOL on)
{
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &on, sizeof(on));
}

// Windows lets a process take the foreground only in some cases (for example when it
// received the last input). The daemon's keyboard hook does not count, so a plain
// SetForegroundWindow fails after the hotkey. A zero-distance mouse move injected by this
// process makes it the last input receiver; that is enough on Windows 10 and 11. The
// thread-input attach is the fallback. Returns the step that worked, 0 if none did.
static int TakeForeground(HWND hwnd)
{
    if (SetForegroundWindow(hwnd) && GetForegroundWindow() == hwnd) return 1;
    INPUT in = {};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;   // dx = dy = 0: the cursor does not move
    SendInput(1, &in, sizeof(in));
    if (SetForegroundWindow(hwnd) && GetForegroundWindow() == hwnd) return 2;
    DWORD fg = GetWindowThreadProcessId(GetForegroundWindow(), nullptr), me = GetCurrentThreadId();
    if (fg && fg != me && AttachThreadInput(me, fg, TRUE)) {
        SetForegroundWindow(hwnd);
        AttachThreadInput(me, fg, FALSE);
        if (GetForegroundWindow() == hwnd) return 3;
    }
    return 0;
}

// The state and the paint buffers, without any window.
static bool Setup(const OverlayInput* in)
{
    ZeroMemory(&g, sizeof(g));
    g.frames = in->frames;
    g.count = in->count;
    g.windows = in->windows;
    g.windowCount = in->windowCount;
    g.s = in->settings;
    g.exportNow = in->exportNow;
    g.exportCtx = in->exportCtx;
    g.others = in->others;
    g.mode = in->startMode;
    g.picked = g.pick = g.typedIndex = -1;
    g.capture.monitor = -1;
    g.pillT = g.glideT = 1;
    for (int i = 0; i < g.count; i++) {
        const RECT& r = g.frames[i].rc;
        UnionRect(&g.bounds, &g.bounds, &r);
        if (r.right - r.left > g.bandW) g.bandW = r.right - r.left;
        g.win[i].frame = &g.frames[i];
    }
    GetCursorPos(&g.cursor);
    LiteLookLoad(LITE_MODE_APP, &g_look);
    ToolsInit(g.s);
    g.tool = (g.s->defaultTool == TOOL_SELECT || ToolById(g.s->defaultTool)) ? g.s->defaultTool : TOOL_PEN;
    g.colorIndex = g.s->defaultColorIndex < g.s->paletteCount ? g.s->defaultColorIndex : 0;
    g.widthPx = g.s->widths[g.s->defaultWidthIndex];
    g.customColor = in->customColor & 0xFFFFFF;
    g.text = in->textStyle;
    if (g.text.size < 6 || g.text.size > 200) g.text.size = g.s->fontSize;
    g.dim = (int)((1 - g.s->dimOpacity) * 256 + .5f);

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = g.bandW;
    bi.bmiHeader.biHeight = -kBand;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    g.bandDC = CreateCompatibleDC(nullptr);
    g.bandBmp = g.bandDC ? CreateDIBSection(g.bandDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (g.bandBmp) g.bandOld = SelectObject(g.bandDC, g.bandBmp);
    g.band = (DWORD*)bits;
    g.mask = (BYTE*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)g.bandW * kBand);
    return g.band && g.mask;
}

static bool MakeWindow(int i)
{
    const RECT& r = g.frames[i].rc;
    // Layered, so that the compositor can fade the dimmed picture in without another paint.
    HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED, kClass, L"LiteSnip", WS_POPUP, r.left, r.top,
                             r.right - r.left, r.bottom - r.top, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    g.win[i].hwnd = h;
    if (!h) {
        LogError(L"overlay window %d failed (%lu)", i, GetLastError());
        return false;
    }
    BOOL off = TRUE;
    DwmSetWindowAttribute(h, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof(off));
    return true;
}

static void ShowMonitor(int i)
{
    OverlayWindow& w = g.win[i];
    if (!w.frame->img.px || w.shown) return;
    // Cloaked while the first frame is drawn, so no empty window ever reaches the screen.
    w.fade = g_look.animations ? .15f : 1.f;
    Opacity(&w, w.fade);
    Cloak(w.hwnd, TRUE);
    ShowWindow(w.hwnd, SW_SHOWNOACTIVATE);
    UpdateWindow(w.hwnd);
    Cloak(w.hwnd, FALSE);
    w.shown = true;
}

// The other monitors, and then the keyboard: a change of the foreground would alter what is still to be grabbed.
static int ShowOthers(int first)
{
    g.others = nullptr;
    for (int i = 0; i < g.count; i++) ShowMonitor(i);
    InputMethod(false);
    const int step = TakeForeground(g.win[first].hwnd);
    SetFocus(g.win[first].hwnd);
    return step;
}

static void Loop(int first, int* foregroundStep)
{
    LARGE_INTEGER t0, t, f;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    bool moving = false;
    while (!g.done) {
        MSG m;
        for (int n = 0; n < 64 && !g.done && PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE); n++) {
            g.ateKey = false;
            DispatchMessageW(&m);
            if (!g.ateKey) TranslateMessage(&m);   // a character only from a key that did nothing else
        }
        if (g.done) break;
        if (g.others && WaitForSingleObject(g.others, 0) == WAIT_OBJECT_0) *foregroundStep = ShowOthers(first);
        QueryPerformanceCounter(&t);
        const double now = (t.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart, passed = now - g.now;
        g.now = now;
        moving = Tick(moving ? (float)passed : 0);
        PaintNow();
        if (GetCapture() || moving) SetCursor(CursorFor(g.cursor));
        if (moving) {
            if (SUCCEEDED(DwmFlush())) continue;   // one step per frame of the screen
            Sleep(1);
            continue;
        }
        MsgWaitForMultipleObjectsEx(g.others ? 1 : 0, &g.others, UntilDue(), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
}

OverlayAction OverlayRun(const OverlayInput* in, OverlayResult* out)
{
    ZeroMemory(out, sizeof(*out));
    bool ok = Setup(in);
    if (!ok) LogError(L"overlay GDI setup failed");
    WNDCLASSW wc = {};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = nullptr;   // WM_SETCURSOR picks it
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    g.prevForeground = GetForegroundWindow();
    for (int i = 0; ok && i < g.count; i++) ok = MakeWindow(i);
    ok = ok && (!in->waitFirst || in->waitFirst());
    if (!ok) {
        OverlayDestroy();
        return OVERLAY_FAILED;
    }
    // The window under the cursor comes first and takes the keyboard focus.
    const int first = in->waitFirst ? in->first : Limit(MonitorIndexAt(g.cursor), 0, g.count - 1);
    ShowMonitor(first);
    DwmFlush();   // returns after the compositor has shown the window
    QueryPerformanceCounter(&out->shown);
    if (!g.others) out->foregroundStep = ShowOthers(first);
    g.ready = true;
    Loop(first, &out->foregroundStep);
    FillResult(out);
    out->paints = g.paints;
    out->paintTicks = g.paintTicks;
    out->paintMaxTicks = g.paintMaxTicks;
    return g.action;
}

HWND OverlayOwnerWindow()
{
    return g.win[0].hwnd;
}

HWND OverlayWindowAt(POINT p)
{
    int i = MonitorIndexAt(p);
    return g.win[i < 0 ? 0 : i].hwnd;
}

void OverlayReleaseGraphics()
{
    EffectReset();   // the frames go next; cached blur pixels are not needed for the export
    for (Panel* p : kPanels) LayerFree(&p->layer);
    PanelShutdown();
    ToolbarFree();
    if (g.mask) HeapFree(GetProcessHeap(), 0, g.mask);
    if (g.bandBmp) {
        SelectObject(g.bandDC, g.bandOld);
        DeleteObject(g.bandBmp);
    }
    if (g.bandDC) DeleteDC(g.bandDC);
    g.mask = nullptr;
    g.band = nullptr;
    g.bandBmp = nullptr;
    g.bandDC = nullptr;
}

void OverlayDestroy()
{
    OverlayReleaseGraphics();
    g.done = true;
    g.typed.close();
    DocFree(&g.doc);
    ShapeFree(&g.live);
    ShapeFree(&g.before);
    ToolsShutdown();
    for (int i = 0; i < g.count; i++) {
        if (g.win[i].hwnd) DestroyWindow(g.win[i].hwnd);
        if (g.win[i].cross) DestroyCursor(g.win[i].cross);
        g.win[i].hwnd = nullptr;
        g.win[i].cross = nullptr;
    }
}
