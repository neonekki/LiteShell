// LiteStart: shared declarations for the resident Start menu process.
#pragma once
#define NOMINMAX
#include <windows.h>
#include <d2d1_3.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <shobjidl_core.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Composition.h>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include "litelog.h"

#define LOG(...) LiteLog(L"app", __VA_ARGS__)

namespace wuc = winrt::Windows::UI::Composition;
using winrt::Windows::Foundation::Numerics::float2;
using winrt::Windows::Foundation::Numerics::float3;
using Bitmap = winrt::com_ptr<IWICBitmapSource>;
using DC = ID2D1DeviceContext;
using Draw = std::function<void(DC*)>;

// Runs make() on a worker thread and posts msg with wParam = gen, lParam = new <what make returned>, for the window to delete.
// Without it the menu would wait for disks, icons, other programs and slow shell extensions.
template <class F> void Async(HWND hwnd, UINT msg, WPARAM gen, F make) {
  std::thread([=]() mutable {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    try {
      auto made = std::make_unique<decltype(make())>(make());
      if (PostMessageW(hwnd, msg, gen, LPARAM(made.get()))) made.release();
    } catch (...) {
      LOG(L"background work for message %u failed", msg);
    }
    winrt::uninit_apartment();
  }).detach();
}

// gfx.cpp
Bitmap IconOf(IWICImagingFactory* wic, IShellItem* item, int px);
Bitmap LoadImageFile(std::wstring const& path);
Bitmap LoadImageThumb(std::wstring const& path, int maxPx);
uint32_t Dominant(uint32_t const* px, size_t n);  // the most vivid hue among premultiplied BGRA pixels; 0 when they are all gray

// shell.cpp: apps, recent files, launching, power and the signed-in user.
struct Entry {
  std::wstring name, target, when;  // target goes to ShellExecuteEx
  Bitmap icon;
  uint64_t time = 0;  // FILETIME of the last use, for Recent
  int use = 0;        // 0 to 300: how often and how lately Windows saw the app started, for search
};
struct Usage;
std::vector<Entry> LoadApps(std::vector<Entry> const& old, int iconPx, uint64_t since, bool full, std::vector<Usage> const& usage);  // reuses old icons by target. since: see Settings::since. Not full: old with new run counts
std::vector<Entry> LoadRecent(size_t count, int iconPx);
// Classic's first page, as in Windows 7: the Start menu's Programs folders (the user's and all users', merged), shortcuts
// before folders, each A to Z, with Store apps (packaged `apps`) among the top-level shortcuts. Reuses old names and icons by target.
struct Node {
  Entry e;  // a folder's target is its path
  std::vector<Node> kids;
  bool folder = false, open = false;
};
std::vector<Node> LoadPrograms(std::vector<Node> const& old, std::vector<Entry> const& apps, int iconPx);
// How often each app was started, from the UserAssist registry key Windows 7's most used list reads. Empty when Windows'
// "Track app launches" is off. id: an AppsFolder parsing name (app ID, or {known folder}\path.exe).
struct Usage {
  std::wstring id;
  uint32_t count;
  uint64_t time;  // FILETIME of the last start
};
std::vector<Usage> LoadUsage();
bool UsageChanged();  // Windows counted a start since the last LoadUsage; quick enough for the menu's thread
// The windows Alt+Tab shows, last used first, without LiteShell's own. Worker threads only; each program's icon is read once.
struct OpenWindow {
  HWND hwnd;
  std::wstring title, app;  // app: the program's name
  Bitmap icon;
};
std::vector<OpenWindow> ListWindows(std::vector<Entry> const& apps, int iconPx);
// These four block while the shell works, so Run() calls them on a worker thread. They return a Windows error code, 0 when it worked.
DWORD Launch(std::wstring const& target, bool admin = false, std::wstring const& args = {}, std::wstring const& folder = {});
DWORD OpenLocation(std::wstring const& target);  // opens Explorer with the app's file or the file selected
DWORD OpenInTerminal(std::wstring const& path);
DWORD MoveToRecycleBin(std::wstring const& path);
DWORD Execute(SHELLEXECUTEINFOW& sei);  // ShellExecuteEx for a worker thread, without Windows' own error message
std::wstring Ago(FILETIME ft);  // "5 minutes ago"
bool IsPackaged(std::wstring const& target);  // Store app: no "Run as administrator"
enum class Power { Lock, SignOut, Sleep, Restart, ShutDown, Hibernate };
void DoPower(Power p);
bool PowerRestricted();  // group policy "Remove Shut Down, Restart, Sleep and Hibernate"
bool CanHibernate();     // hibernation turned on (powercfg /hibernate on)
struct PlaceItem {
  std::wstring name, target;
  wchar_t const* glyph = nullptr;
  Bitmap icon;
  bool sep = false;
};
std::vector<PlaceItem> LoadPlaces(int iconPx, bool withIcons = true);
std::wstring UserName();
Bitmap UserPicture();

// search.cpp: the search sources, command prefixes, the calculator, their ranking, and what Enter does on a row.
// target: AppsFolder name (App), path (File), address (Setting), number (Power, Process: its id, Window: its HWND), SysCmd id (Command).
enum class Kind { Calc, Run, App, Setting, File, Web, Power, Prefix, Command, Process, Section, Window };
enum class Prefix { None, Run, Calc, Web, Files, Settings };
struct ParsedQuery {
  Prefix prefix = Prefix::None;
  std::wstring_view body;  // trimmed text after the prefix
};
ParsedQuery ParsePrefix(std::wstring_view query);
struct Result {
  Kind kind;
  std::wstring name, sub, target;
  Bitmap icon;
  size_t hit = 0, hitLen = 0;  // matched characters in name
  std::wstring badge;          // right-aligned text of its own, such as a process' memory
  wchar_t const* glyph = nullptr;
  bool confirm = false;        // ask before Run()
};
enum Chip { ChipAll, ChipApps, ChipFiles, ChipSettings, ChipCommands };
// Calculator or path row, then matches by score, then files, then web. `files` come from FileSearch, `windows` from ListWindows.
std::vector<Result> Search(std::wstring_view query, Chip chip, std::vector<Entry> const& apps, std::vector<Result> const& files,
                           std::vector<std::pair<std::wstring, uint64_t>> const& used = {},
                           bool withSettings = true, std::vector<Entry> const& tasks = {}, std::vector<OpenWindow> const& windows = {});
bool NameMatches(std::wstring_view name, std::wstring_view query);  // a word of name starts with query
int MatchQuery(std::wstring_view name, std::wstring_view query, size_t* at = nullptr);  // 0 start, 1 later word, 2 initials, -1 none
std::wstring FileTypeOf(std::wstring const& path);  // reads the disk: worker threads only
std::wstring QuoteArg(std::wstring_view s);  // one command line argument
// Every Control Panel task ("Adjust the appearance and performance of Windows"), from the shell's All Tasks folder: no
// Windows Search needed. target: the task's parsing name, which Run looks up again, as task items do not parse back.
std::vector<Entry> LoadTasks();
// Finds files on a worker thread: the Windows Search index, or the user's folders when that service is off. Posts msg with
// wParam = gen, lParam = new std::vector<Result>, again with a longer list while the folders are still being read.
// The next call stops the one before. Call it with an empty query when the search box empties: it frees what was read.
void FileSearch(HWND hwnd, UINT msg, std::wstring query, unsigned gen, int iconPx, size_t maxResults = 6);
std::vector<Result> LoadRecentFiles(size_t count, int iconPx);  // for the file view while nothing is typed; worker threads only
// What Enter and the menu of a row do. Runs on a worker thread and posts msg, lParam = new Done, when it is done.
enum class Act { Open, Admin, Location, Terminal, Recycle, Uninstall, Close };  // Open: whatever the row's kind stands for, such as ending a process
struct Done {
  Result r;
  Act act;
  bool ok = false;
  std::wstring text;  // for the user: "Volume 40%", or what went wrong. Often empty
};
void Run(HWND hwnd, UINT msg, Result const& r, Act act = Act::Open);  // on the menu's thread, before the menu closes
bool CopyClipboardText(std::wstring const& text);
void LoadCommands();  // worker threads only: lists the programs on PATH for the run row, at start and after a change of the environment
int SelfCheck();  // failed checks; `LiteStart.exe -selftest` returns it

// raycast.cpp: system commands, the process list and the file preview.
struct SysCmd {
  std::wstring id, name, desc, keywords;
  wchar_t const* glyph;
  bool opensView = false;  // the menu opens a view of its own; Run() does nothing
  bool confirm = false;    // ask first. A command with a view: before the action on one of its rows
};
struct ProcInfo {
  DWORD pid = 0;
  std::wstring name, path;
  uint64_t memBytes = 0;
  bool hasWindow = false;
  Bitmap icon;
};
struct FilePreview {
  std::wstring path, name, folder, type, sizeText, modifiedText;
  bool isDir = false, isImage = false, isText = false;
  Bitmap thumb, icon;
  std::wstring textSnippet;
};
std::vector<SysCmd> const& SystemCommands();
std::wstring RunSystemCommand(std::wstring const& id, bool* ok);  // worker threads only; returns text for the user
std::vector<ProcInfo> LoadProcesses(int iconPx);                  // worker threads only
std::vector<Result> SearchProcesses(std::vector<ProcInfo> const& procs, std::wstring_view query);  // programs with a window first
DWORD KillProcessByPid(DWORD pid);
void RequestFilePreview(HWND hwnd, UINT msg, std::wstring path, unsigned gen, int iconPx);  // posts wParam = gen, lParam = new FilePreview
std::wstring FormatSize(uint64_t bytes);

// prefs.cpp: %APPDATA%\LiteStart\settings.ini (schema version 2) and state.json (pins, most used).
struct Pin {
  std::wstring folder;             // empty: a single app
  std::vector<std::wstring> apps;  // app targets, as in Entry
};
enum class Layout { Classic, Bar };
enum class Style { Lite, Win11 };
struct Settings {
  bool enabled = false;  // LiteStart replaces the Windows Start menu
  Layout layout = Layout::Classic;
  Style style = Style::Lite;
  int material = 0;      // 0 acrylic, 1 Mica, 2 Mica Alt, 3 solid
  bool compact = false;  // Compact view: rows of 32 instead of 40
  bool mostUsed = true, recent = true;
  bool windows = true, settings = true, commands = true, files = true, folders = true;  // what Search finds; folders: among the files
  int web = 0;                   // 0 the default browser's engine, then kWebEngines in search.cpp
  std::wstring hide, locations;  // ';' separated name patterns to leave out, folders to search
  // The rest is state.json.
  bool hasPins = false;  // false until the user's pins are saved once
  bool unread = false;   // state.json is there but could not be read: SaveState reads it first or saves nothing
  std::vector<Pin> pins;
  uint64_t since = 0;    // FILETIME of the last Ranking reset: search ignores Windows' run counts of apps not started after it
  std::vector<std::pair<std::wstring, uint64_t>> used;  // apps opened from LiteStart, newest first: target, FILETIME
};
Settings LoadSettings();           // at start: both files, defaults when missing
void ReloadSettings(Settings& s);  // settings.ini alone, after the Hub changed it; the pins and the used list stay
bool SaveEnabled(bool on);         // [general] enabled, the only key LiteStart writes
void SaveState(Settings& s, bool wait = false);  // pins and most used, written by a worker thread; wait: before the process ends
void SetSearchOptions(Settings const& s);  // search.cpp: what Search and FileSearch read from the settings; call after each change
bool Hidden(std::wstring_view name);  // matches a pattern of [search] hide; any thread

// install.cpp
// Blocks (on = false) or restores the stock Start and Search hosts. Needs admin: run as `LiteStart.exe -stock off|on|defer`.
// kill: also stop the running hosts (off). `defer` blocks without stopping them, so Windows' menu works until the restart.
int Stock(bool on, bool kill = true);
bool StockBlocked();                    // LiteStart's block on the stock Start host is in place
bool RunElevated(wchar_t const* args);  // runs this exe as admin and waits; false if refused or failed
bool StockMenuPresent();                // Windows' own Start menu files exist (debloat tools often delete them)
void Unhook();                          // asks LiteHook.dll to leave explorer.exe
