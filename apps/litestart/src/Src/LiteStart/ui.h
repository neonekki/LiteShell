// ui.h: what the files of the menu share: its state, its controls, and the functions each file gives the others.
#pragma once
#include "tokens.h"
#include <oleacc.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <thread>
#include <winrt/Windows.UI.Composition.Desktop.h>

using ms = std::chrono::milliseconds;

constexpr UINT WM_APP_LOADED = WM_APP + 1, WM_APP_FILES = WM_APP + 2, WM_APP_PREVIEW = WM_APP + 3, WM_APP_APPS = WM_APP + 4, WM_APP_CALL = WM_APP + 5,
               WM_APP_DONE = WM_APP + 6, WM_APP_WINDOWS = WM_APP + 7;
enum Timer : UINT_PTR { kTimerLoad = 1, kTimerRelease, kTimerFocus, kTimerCaret, kTimerBoost, kTimerStatus, kTimerBar, kTimerTip, kTimerTrim, kTimerTrimCheck };

enum Page { Home, Find };                                             // Home: the layout's first page. Find: the search view
constexpr unsigned kHome = 1u << Home, kFind = 1u << Find, kEvery = ~0u;  // the pages a control is on
enum class View { Root, Files, Processes };                           // what the search view searches

// ---- drawing: gfx.cpp. Sizes in DIPs, colors 0xAARRGGBB
enum class Align { Left, Center, Right };
void GfxInit();     // the factories, once
void GfxTrim();     // trims DXGI/WARP scratch buffers while keeping the device warm
void GfxRelease();  // drops the drawing device; the next Paint makes a new one
wuc::SpriteVisual Paint(float w, float h, Draw const& draw);  // a new w × h visual with its own surface
void Repaint(wuc::SpriteVisual const& sprite, Draw const& draw);
wuc::CompositionSurfaceBrush Pixels(int w, int h, std::vector<uint32_t> const& bgra);  // premultiplied, 1 to 1
winrt::Windows::UI::Color WinColor(unsigned argb);
unsigned Fade(unsigned argb, float opacity);
void Fill(DC* dc, D2D1_RECT_F r, float radius, unsigned argb);
void Outline(DC* dc, D2D1_RECT_F r, float radius, unsigned argb, float width = 1);  // inside r
void Text(DC* dc, std::wstring_view s, Type type, D2D1_RECT_F r, unsigned argb, Align align = Align::Left);  // one line, centered vertically
void TextHit(DC* dc, std::wstring_view s, Type type, D2D1_RECT_F r, unsigned argb, size_t hit, size_t hitLen);  // matched letters semibold
void TextWrap(DC* dc, std::wstring_view s, Type type, D2D1_RECT_F r, unsigned argb);
void Glyph(DC* dc, wchar_t const* glyph, float size, D2D1_RECT_F r, unsigned argb);  // Segoe Fluent Icons, centered in r
void Image(DC* dc, IWICBitmapSource* bmp, D2D1_RECT_F r);
void ImageContain(DC* dc, IWICBitmapSource* bmp, D2D1_RECT_F r);
void CircleImage(DC* dc, IWICBitmapSource* bmp, D2D1_RECT_F r);
float TextWidth(std::wstring_view s, Type type);
size_t TextCharAt(std::wstring_view s, Type type, float x);  // the character boundary nearest to x

// ---- motion: motion.cpp. With animations off everything lands at once
void Animate(wuc::CompositionObject const& v, wchar_t const* prop, std::optional<float> from, float to, Motion const& m);  // no from: from where it is
void Animate(wuc::CompositionObject const& v, wchar_t const* prop, std::optional<float2> from, float2 to, Motion const& m);
void Animate(wuc::CompositionObject const& v, wchar_t const* prop, std::optional<float3> from, float3 to, Motion const& m);
void SetNow(wuc::CompositionObject const& v, wchar_t const* prop, float to);
void SetNow(wuc::CompositionObject const& v, wchar_t const* prop, float2 to);
void SetNow(wuc::CompositionObject const& v, wchar_t const* prop, float3 to);
void Play(std::function<void()> const& motions, std::function<void()> done);  // done runs once all motions started inside have ended
void EndBoost();

// ---- controls: controls.cpp
enum class Drag { Move, Drop, Cancel };

struct Element {  // something to hover, focus and press
  std::wstring name, value;  // for screen readers
  std::function<void()> act, menu;  // click or Enter; right click or the Menu key
  std::function<void(Drag, float x, float y)> drag;  // the mouse, in panel DIPs, once it moved away from the press
  long role = ROLE_SYSTEM_PUSHBUTTON;
  int checked = -1;   // 0 or 1 for what can be on
  int expanded = -1;  // 0 collapsed, 1 expanded
  bool disabled = false;
};

struct Hot : Element {  // a control at a fixed place
  D2D1_RECT_F r{};      // panel DIPs
  float radius = kRadius;
  unsigned pages = kEvery;
  int group = 0;  // Tab goes from group to group, by number; the search box is 0
  bool off = false;
  std::wstring tooltip;
  wuc::Visual v{nullptr};  // shown only on those pages
};

struct Row : Element {
  std::wstring key;  // what the row shows. The same key: the same picture, so it is not drawn again, and the same row after a change
  float h = 0;
  std::function<void(DC*, float w)> paint;  // at 0, 0
  bool rest = false;  // a heading or a gap: neither hover nor selection
  float y = 0;        // set by List
  wuc::SpriteVisual v{nullptr};
};

struct Plate {  // a rounded rectangle that moves without being drawn again
  wuc::ShapeVisual v{nullptr};
  wuc::CompositionRoundedRectangleGeometry shape{nullptr};
  wuc::CompositionColorBrush brush{nullptr};
  float inset = 0;
  void Build(wuc::ContainerVisual const& parent, unsigned argb, float radius, float outline = 0);  // outline: its width, instead of a fill
  void Put(D2D1_RECT_F r, bool slide = false);
};

struct Hover {  // two plates in turn: one fades out where the pointer was, the other fades in where it is
  Plate plate[2];
  int now = 0;
  bool on = false;
  void Build(wuc::ContainerVisual const& parent);
  void Show(D2D1_RECT_F r, float radius);
  void Hide();
  void Press(bool down);
};

// A column of rows that scrolls. Only rows near the view are drawn. Keep one per list in the layout's own struct, so it outlives the build.
struct List {
  D2D1_RECT_F view{};  // panel DIPs
  Page page = Home;
  int group = 1;
  std::vector<Row> rows;
  int sel = -1;  // the row with the accent bar, -1: none
  float scroll = 0, height = 0;
  bool wide = false;  // the scroll bar is expanded
  wuc::ContainerVisual clip{nullptr}, body{nullptr}, stack{nullptr};
  Hover hover;
  Plate pick, bar, track, thumb;
  std::function<void(float)> onScroll;

  void Build(wuc::ContainerVisual const& parent, D2D1_RECT_F at, Page on, int tabGroup);
  void Set(std::vector<Row> next, bool slide = false);  // slide: rows that stay move to their new place, new ones fade in
  void Scroll(float to, bool glide = true);
  void Show(int i);                          // scrolls until row i is in view
  void Select(int i, bool slide = true);
  int Next(int from, int dir) const;         // the next row that is not at rest, or from
  int At(float x, float y) const;            // the row at a panel point, or -1
  D2D1_RECT_F Rect(int i) const;             // row i's highlight, in panel DIPs
  D2D1_RECT_F Thumb() const;                 // the scroll bar's thumb, from the top left of the view
  void MoveThumb(bool glide);
  void Widen(bool on);
  float ViewW() const { return view.right - view.left; }
  float ViewH() const { return view.bottom - view.top; }
  float Most() const { return std::max(0.f, height - ViewH()); }  // the furthest it scrolls

 private:
  void Ensure(float top, float bottom, bool fade);
};

struct Tabs {  // text tabs with an accent underline
  std::vector<Hot> hots;
  std::vector<std::wstring> names;
  wuc::SpriteVisual labels{nullptr};
  Plate line;
  int on = 0;
  size_t first = 0;  // in g.hots
  void Build(wuc::ContainerVisual const& parent, float x, float y, std::vector<std::wstring> tabs, unsigned pages, int group, std::function<void(int)> pick);
  void Set(int i);
  void Show(bool on);
};

struct Focus {  // an element: row i of a list, or without a list g.hots[i]
  List* list = nullptr;
  int i = -1;
  explicit operator bool() const { return i >= 0; }
  bool operator==(Focus const&) const = default;
};

struct RowText {
  Bitmap icon;                     // or
  wchar_t const* glyph = nullptr;
  std::wstring name, detail, end;  // detail follows the name, end is at the right edge
  size_t hit = 0, hitLen = 0;      // matched letters of name
  float indent = 0;
  wchar_t const* arrow = nullptr;  // a glyph at the right edge
};
float RowH();                                 // a row: 40, or 32 in compact view, times the text size
Row TextRow(RowText t);                       // icon and one line; set act and menu yourself
Row Heading(std::wstring text);

float3 Snap(float x, float y);                // whole screen pixels, so text stays sharp at 125% and 150%
void Place(wuc::ContainerVisual const& parent, wuc::Visual const& v, float x, float y);
void Remove(wuc::Visual const& v);
Hot& AddHot(D2D1_RECT_F r, std::wstring name, unsigned pages, int group, std::function<void()> act);
Hot& IconButton(wuc::ContainerVisual const& parent, D2D1_RECT_F r, wchar_t const* glyph, std::wstring name, unsigned pages, int group, std::function<void()> act);
Hot& Button(wuc::ContainerVisual const& parent, D2D1_RECT_F r, std::wstring label, unsigned pages, int group, std::function<void()> act, bool accent = false, bool critical = false);

void BuildField(wuc::ContainerVisual const& parent, D2D1_RECT_F r, float radius, bool boxed);  // the search box. boxed: its own fill and accent line
void ResizeField(D2D1_RECT_F r);
void UpdateField();                            // after a change of its text, caret, prompt or view
void BlinkCaret();                             // the caret's timer
void StopCaret();
void TooltipTimer();
void HideTooltip();
void DropTooltip();
D2D1_RECT_F FieldText();                       // where clicks select text
size_t FieldChar(float x);

void BuildFocus();                             // the hover plates and the focus ring; last, over the layout
bool Live(Hot const& h);
bool Live(List const& l);
Element const* Get(Focus f);                   // null when there is no such element
D2D1_RECT_F RectOf(Focus f);
Focus Under(float x, float y);
void SetOver(Focus f, bool ring = false);      // moves the hover highlight, and the focus ring for keyboard use
void PressOver(bool down);                     // the pressed look of what the mouse is on
void DropControls();                           // forgets the search box and the scroll bars
void OnMouse(float x, float y);
void UnderCursor();                            // hovers what is under the mouse now
bool GrabBar(float x, float y);                // a press on a scroll bar; true when it took it
bool DragBar(float y);
void DropBar();
void BarTimer();
void Activate();
void Context(bool keyboard);
void Wheel(float notches);
void Navigate(float dx, float dy);             // the nearest element that way
void NextGroup(int dir);                       // Tab

// ---- menus: menus.cpp
struct Key {
  UINT vk = 0;
  bool ctrl = false, shift = false;
};
std::wstring KeyText(Key k);  // "Ctrl+Shift+C"
struct MenuItem {
  wchar_t const* glyph = nullptr;
  Bitmap icon;
  std::wstring label;
  std::function<void()> act, menu;
  Key key;            // shown at the right; whoever makes the items also handles it
  bool line = false;  // a separator above it
  bool danger = false;
  bool disabled = false;
};
void OpenMenu(std::vector<MenuItem> items, bool keyboard = false);  // beside g.anchor. keyboard: starts on the first item
void CloseMenu();
void DropMenu();
bool MenuOpen();
bool MenuKey(UINT vk);
bool MenuChar(wchar_t ch);
void AppMenu(std::wstring const& name, std::wstring const& target);
void AccountMenu();
void PowerMenu();
void BarMoreMenu();

// ---- pins: pins.cpp. The functions on a list of pins only change the list
bool Pinned(std::wstring const& target);
void Unpin(std::vector<Pin>& pins, std::wstring const& target);  // also out of a folder; a folder of 1 becomes a plain pin
void MovePin(std::vector<Pin>& pins, size_t from, size_t to);    // in front of the pin that is at `to` now
void JoinPins(std::vector<Pin>& pins, size_t from, size_t into);  // into a folder
void Ungroup(std::vector<Pin>& pins, size_t at);
void PinsChanged();  // saves them and shows them
void FirstRunPins();
void StartRename(size_t pin);  // in the search box
void EndRename(bool keep);
int PinsSelfCheck();

// ---- the layouts: classic.cpp, bar.cpp. Each keeps its visuals in its own struct
float2 ClassicSize();
void BuildClassic();
void FillClassic(bool slide = false);  // the lists and pins again, into what is already drawn
void DropClassic();                    // forgets the visuals
void BuildFooter();                    // account or status, settings and power
float FooterH();
void Say(std::wstring text, bool bad = false);  // a short message in the footer
void MoveFooter(bool slide);           // to the panel's bottom
bool FoldClassic();                    // closes the open folders; true when there were any
bool CloseLetterGrid();                // closes the letter jump grid if open
float2 BarSize();
void BuildBar();
void FillBar(bool slide = false);
void DropBarView();
void BarPage();                        // Bar's size for the page on screen
void BarSearchHeight(float contentH);  // Bar Lite: fit height to search results
bool BarHomeKey(UINT vk);              // Left/Right/Down on Bar's shelf when box is empty
void AskConfirm(Result const& r);      // in-place confirm in the search details pane
bool ConfirmOpen();
void CloseConfirm();
bool CloseAllApps();                   // Classic Lite: return from All apps A-Z view to Home
float PanelRadius();
float ItemRadius();

// ---- search: searchview.cpp
void BuildSearch(wuc::ContainerVisual const& page, D2D1_RECT_F area);
void DropSearch();
void UpdateResults();
void OnQuery();                           // the text changed
void AskFiles();
void SetView(View v);                     // file search, end process, or back to Root
void SetChip(int chip);
bool SearchKey(UINT vk, bool ctrl, bool shift);  // true when handled
std::vector<MenuItem> ResultActions(Result const& r);  // Enter runs the first; the only place that says what a result can do
void RunSelected();
void SelectedMenu();
void ShowPreview(std::unique_ptr<FilePreview> p, unsigned gen);
wchar_t const* SearchPrompt();

// ---- screen readers: a11y.cpp
LRESULT AccessObject(WPARAM wp);
LONG AccessChild(Focus f);

// ---- data: lists.cpp
struct Loaded {
  std::vector<Entry> apps, recent;
  std::vector<Node> tree;  // Classic only
  std::vector<Usage> usage;
  std::vector<Entry> tasks;  // Control Panel tasks, for search
  std::vector<PlaceItem> places;
  bool full = false;         // the app list was read again, not only run counts and recent files
};
int AppIndex(std::wstring const& target);
std::vector<Entry> RecentItems(size_t most);  // apps opened from here and Windows' recent files, newest first
std::vector<int> MostUsed(size_t most);       // indexes into g.apps
void WatchApps();
void StartLoad();
void TakeLoaded(std::unique_ptr<Loaded> loaded);
bool ListsOutdated();                         // Windows reported an app change, or counted a start or a recent file since the last load
void Background(std::function<void()> job);   // on its own thread with COM
void OnUi(std::function<void()> call);        // from any thread
void Do(Result const& r, Act act = Act::Open);  // what a row does, on a worker thread. Asks first when it must, and closes the menu when something opens
void Open(std::wstring const& name, std::wstring const& target, Act act = Act::Open);  // Do for an app, a folder or an address
void TakeDone(std::unique_ptr<Done> done);    // the answer: the used list, and what to tell the user
void OpenHub();                               // the settings

// ---- the hook in explorer: hook.cpp
void DropInjection();
void Inject();
void Hook();
void SetEnabled(bool on);

// ---- the panel: panel.cpp
int Room();                              // window pixels around the panel, for its shadow
void BuildPanel();                       // W × H: shadow, material, border and the layers in g
void DropPanel();
extern float W, H;  // the panel, in DIPs
void SizePanel(float w, float h, bool slide);  // Bar grows and shrinks
inline void SizePanel(float h, bool slide) { SizePanel(W, h, slide); }
void Fit();                              // sizes and places the window on g.mon and shows it
void Enter(bool reopening);
void Leave(std::function<void()> done);

// ---- the window: window.cpp
void Connect();                          // compositor and window target, once
void Rebuild();                          // everything, in place
void Refresh(bool slide = false);        // what the lists show
void ShowHots();                         // the visuals of the controls on this page
void TurnPage();                         // after a change of the query or the view: shows Visible()
void Show(HMONITOR mon = nullptr);       // null: the cursor's
void Hide();
void Reset();                            // an empty search box, the first page
void ScheduleTrim();                     // trims cold working-set pages once hidden work settles
void SetIdleEco(bool idle);              // EcoQoS ON while hidden (E-cores), OFF while shown (instant open)
LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
void LogError(wchar_t const* where);     // in a catch block: the exception goes to the log

// ---- state
extern float W, H;  // the panel, in DIPs

struct State {
  HWND hwnd{}, edit{};  // edit: a hidden real EDIT control handles typing, IME, clipboard and undo; the menu draws its text
  WNDPROC editProc{};
  wuc::Compositor comp{nullptr};
  wuc::Desktop::DesktopWindowTarget target{nullptr};

  // What is drawn. Null while nothing is: before the first opening, and 30 s after closing
  wuc::ContainerVisual root{nullptr}, slide{nullptr};  // root: scale and shadow room. slide: moves when the menu opens and closes
  wuc::ContainerVisual back{nullptr}, panel{nullptr}, front{nullptr};  // clipped to the panel, below and among the contents; front: above, not clipped
  wuc::ContainerVisual pages[2]{nullptr, nullptr};
  Page at = Home;  // the page on screen
  std::vector<Hot> hots;
  std::vector<List*> lists;
  Hover hover;
  Plate ringOut, ringIn;
  Focus over;  // under the mouse, or reached with the keyboard
  bool ring = false;  // with the keyboard
  struct {
    wuc::ContainerVisual v{nullptr};
    size_t first = 0;  // in hots
    Focus from;        // where the keyboard was
    Hover hover;
  } menu;
  D2D1_RECT_F anchor{};  // the element or the point the next menu opens beside

  HMONITOR mon{};
  RECT work{};
  float scale = 1;
  int iconPx = 48;
  bool dirty = true;      // the look, the scale or the settings changed: build again
  bool outdated = false;  // only the lists changed
  bool lookDirty = false; // WM_SETTINGCHANGE arrived while hidden; reload on next Show()
  bool cmdsDirty = false; // Environment changed while hidden; reload PATH commands on next Show()
  bool shown = false, closing = false;
  bool left = false;      // left-aligned taskbar

  Settings set;
  std::vector<Entry> apps, recent;
  std::vector<Node> tree;    // Classic's programs
  std::vector<Usage> usage;  // Windows' run counts
  std::vector<Entry> tasks;  // Control Panel tasks, for search
  std::vector<PlaceItem> places;
  std::vector<OpenWindow> windows;  // for search, listed each time the menu opens
  std::wstring user;
  Bitmap avatar;
  bool loading = false, again = false, stale = false, showOnLoad = false;  // again: a load was asked for during another
  bool saveUsed = false;  // set.used changed and is not on disk yet

  // Search
  std::wstring query, rename;
  int renaming = -1;  // index in set.pins of the folder being renamed in the search box
  Chip chip = ChipAll;
  View view = View::Root;
  std::vector<Result> results, files, recentFiles;
  std::vector<ProcInfo> procs;
  bool procsLoading = false, filesPending = false;
  unsigned gen = 0;  // matches file results to the query that asked for them
  std::wstring status;
  bool statusBad = false;

  // Mouse and focus
  POINT mouse{-1, -1};
  bool selecting = false, pressed = false, dragging = false;
  size_t selAnchor = 0;
  D2D1_POINT_2F press{};
  Focus held;             // what the mouse button went down on
  ULONGLONG openTime = 0;  // tick count when Show() was called; suppresses immediate deactivation
  bool focused = false;   // the menu got the foreground since it opened

  HMODULE dll{};  // LiteHook.dll while it is being injected
  HHOOK inject{};
  HWND hookWnd{};  // the window LiteHook.dll reports to; exists while Enabled is on
};
extern State g;

inline bool Classic() { return g.set.layout == Layout::Classic; }
inline bool Bar() { return g.set.layout == Layout::Bar; }
inline bool Lite() { return g.set.style == Style::Lite; }
inline bool Win11() { return g.set.style == Style::Win11; }
inline int Material() { return g.set.material; }  // 0 acrylic, 1 Mica, 2 Mica Alt, 3 solid
inline Page Visible() { return g.query.empty() && g.view == View::Root ? Home : Find; }
inline bool In(D2D1_RECT_F r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
inline D2D1_RECT_F Move(D2D1_RECT_F r, float dx, float dy) { return {r.left + dx, r.top + dy, r.right + dx, r.bottom + dy}; }
inline D2D1_RECT_F Grow(D2D1_RECT_F r, float by) { return {r.left - by, r.top - by, r.right + by, r.bottom + by}; }
