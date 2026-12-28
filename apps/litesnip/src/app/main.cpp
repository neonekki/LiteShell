// LiteSnip.exe: the capture process. Lited keeps one waiting and wakes it on each hotkey press; it exits when the
// capture is finished or cancelled, which returns all its memory to Windows.
//
// Order matters for speed and for the frozen-frame feel:
//   1. read settings.ini
//   2. a thread grabs the monitor under the cursor, then the others, while the window list and the overlay are made
//   3. the overlay shows (WIC and Windows' notifications load only at the end)
//   4. after the user finishes: crop, draw the annotations, copy. The screen is free again and the next capture
//      may start; the PNG, the file and the notification follow
//
// Command line:
//   --standby <lited pid>  wait for Lited's go signal first
//   --capture              start a capture at once
//   --t0 <qpc>             QueryPerformanceCounter at the hotkey press, for latency logging
//   --settings <path>      use another settings.ini (development and tests)
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <psapi.h>
#include <stdlib.h>
#include "app/overlay.h"
#include "app/saveas.h"
#include "tools/render.h"
#include "common/log.h"
#include "common/notify.h"
#include "common/paths.h"
#include "common/protocol.h"
#include "appid.h"
#include "common/settings.h"
#include "core/capture.h"
#include "core/finish.h"
#include "core/filename.h"
#include "core/winlist.h"

static Settings g_settings;
static bool g_overlayOpen;

static unsigned Ms(long long from, long long to, long long freq)
{
    return from && to > from ? (unsigned)((to - from) * 1000 / freq) : 0;
}

// An error must be seen: Windows holds notifications back while a window fills the screen, as the overlay does, and
// they can be turned off. A message box shows it then.
static void ShowError(const Notification& n)
{
    LogError(L"%s: %s", n.title, n.text);
    if (g_overlayOpen || !NotifyShow(n))
        MessageBoxW(g_overlayOpen ? OverlayOwnerWindow() : nullptr, n.text, n.title,
                    MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
}

void NotifyUser(const wchar_t* title, const wchar_t* fmt, ...)
{
    wchar_t text[1025];   // wvsprintfW writes at most 1024 characters
    va_list a;
    va_start(a, fmt);
    wvsprintfW(text, fmt, a);
    va_end(a);
    ShowError(Notification{ title, text, nullptr, nullptr });
}

const wchar_t* ErrorText(DWORD error)
{
    static wchar_t text[256];
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0, text, ARRAYSIZE(text), nullptr);
    while (n && text[n - 1] <= L' ') text[--n] = 0;
    if (!n) wsprintfW(text, L"Error 0x%08lX.", error);
    return text;
}
static const wchar_t* ModeName(int mode)
{
    return mode == MODE_WINDOW ? L"window" : mode == MODE_FULLSCREEN ? L"fullscreen" : L"region";
}

// state.ini: what LiteSnip remembers between captures. [capture] last_mode is what
// remember_last_mode restores; [annotation] custom_color is the custom color swatch, and
// text_font, text_size, text_bold, text_italic, text_underline the text format bar.
// Kept out of settings.ini so LiteSnip never rewrites the user's settings on its own.
struct AppState {
    int lastMode;          // -1 if none
    DWORD customColor;
    wchar_t saveAsFolder[MAX_PATH];   // [saving] last_save_as_folder, empty if none
    TextStyle text;        // size 0: [annotation] font_size
};

static bool SameText(const TextStyle& a, const TextStyle& b)
{
    return !lstrcmpW(a.face, b.face) && a.size == b.size && a.bold == b.bold && a.italic == b.italic &&
           a.underline == b.underline;
}
static const DWORD kDefaultCustomColor = 0xFFFFFF;

static AppState LoadState()
{
    AppState st = {};
    st.lastMode = -1;
    st.customColor = kDefaultCustomColor;
    IniDoc doc;
    IniInit(&doc);
    wchar_t v[32];
    if (IniLoadFile(&doc, PathStateFile()) == INI_OK) {
        if (IniGet(&doc, L"capture", L"last_mode", v, 32))
            for (int m = MODE_REGION; m <= MODE_FULLSCREEN; m++)
                if (!lstrcmpiW(v, ModeName(m))) st.lastMode = m;
        COLORREF c;
        if (IniGet(&doc, L"annotation", L"custom_color", v, 32) && ParseHexColor(v, &c)) st.customColor = c;
        IniGet(&doc, L"saving", L"last_save_as_folder", st.saveAsFolder, MAX_PATH);
        IniGet(&doc, L"annotation", L"text_font", st.text.face, LF_FACESIZE);
        if (IniGet(&doc, L"annotation", L"text_size", v, 32)) st.text.size = _wtoi(v);
        if (IniGet(&doc, L"annotation", L"text_bold", v, 32)) st.text.bold = !lstrcmpiW(v, L"true");
        if (IniGet(&doc, L"annotation", L"text_italic", v, 32)) st.text.italic = !lstrcmpiW(v, L"true");
        if (IniGet(&doc, L"annotation", L"text_underline", v, 32)) st.text.underline = !lstrcmpiW(v, L"true");
    }
    IniFree(&doc);
    return st;
}

// Writes the values that differ from old. Losing them is harmless, so a failure is only logged.
static void SaveState(const AppState& old, const AppState& now)
{
    bool folderChanged = lstrcmpW(old.saveAsFolder, now.saveAsFolder) != 0;
    bool textChanged = !SameText(old.text, now.text);
    if (old.lastMode == now.lastMode && old.customColor == now.customColor && !folderChanged && !textChanged) return;
    IniDoc doc;
    IniInit(&doc);
    IniLoadFile(&doc, PathStateFile());   // missing is fine: the file is created
    bool ok = true;
    if (now.lastMode >= 0 && now.lastMode != old.lastMode)
        ok = IniSet(&doc, L"capture", L"last_mode", ModeName(now.lastMode));
    if (ok && now.customColor != old.customColor) {
        wchar_t hex[8];
        wsprintfW(hex, L"#%06X", now.customColor & 0xFFFFFF);
        ok = IniSet(&doc, L"annotation", L"custom_color", hex);
    }
    if (ok && folderChanged) ok = IniSet(&doc, L"saving", L"last_save_as_folder", now.saveAsFolder);
    if (ok && textChanged) {
        wchar_t size[12];
        wsprintfW(size, L"%d", now.text.size);
        ok = IniSet(&doc, L"annotation", L"text_font", now.text.face) && IniSet(&doc, L"annotation", L"text_size", size) &&
             IniSet(&doc, L"annotation", L"text_bold", now.text.bold ? L"true" : L"false") &&
             IniSet(&doc, L"annotation", L"text_italic", now.text.italic ? L"true" : L"false") &&
             IniSet(&doc, L"annotation", L"text_underline", now.text.underline ? L"true" : L"false");
    }
    if (!ok || !IniSaveFile(&doc, PathStateFile())) LogError(L"could not write %s", PathStateFile());
    IniFree(&doc);
}

// Opens Explorer on the folder of path with the file selected.
static void ShowInFolder(const wchar_t* path)
{
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path);
    HRESULT hr = pidl ? SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0) : E_FAIL;
    if (pidl) ILFree(pidl);
    if (FAILED(hr)) LogError(L"could not open the folder of %s (0x%08lX)", path, (unsigned long)hr);
    if (SUCCEEDED(co)) CoUninitialize();
}

// play_sound: the system notification sound. winmm.dll loads only when a sound plays.
static void PlayDoneSound(bool wait)
{
    typedef BOOL(WINAPI * PlaySoundFn)(LPCWSTR, HMODULE, DWORD);
    static PlaySoundFn play;
    if (!play) {
        HMODULE winmm = LoadLibraryExW(L"winmm.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        play = winmm ? (PlaySoundFn)(void*)GetProcAddress(winmm, "PlaySoundW") : nullptr;
        if (!play) {
            LogError(L"play_sound: winmm.dll is not available");
            return;
        }
    }
    const DWORD kAlias = 0x00010000, kAsync = 0x0001, kNoDefault = 0x0002;   // SND_ALIAS, SND_ASYNC, SND_NODEFAULT
    play(L"SystemNotification", nullptr, kAlias | kNoDefault | (wait ? 0 : kAsync));
}

// Tells what became of a capture. Every way out of here says so when the picture is not where the user expects it.
static void Finished(const FinishResult& r)
{
    const bool copied = r.clip == CLIP_OK, failed = FAILED(r.error);
    LogDebug(L"finished: copied %d, saved %d %s", copied, r.saved, r.path);
    if (r.saved && g_settings.openFolderAfterSave) ShowInFolder(r.path);
    const wchar_t* why = r.clip == CLIP_BUSY ? L"Another program is using the clipboard." : L"The clipboard did not take the picture.";
    const wchar_t* file = r.saved ? r.path : nullptr;
    const wchar_t* image = r.thumb[0] ? r.thumb : nullptr;
    if (copied && !failed) {
        if (g_overlayOpen) {   // the user sees that it worked, and a notification would be in the way
            if (g_settings.playSound) PlayDoneSound(false);
            return;
        }
        const wchar_t* name = r.path;
        for (const wchar_t* p = r.path; *p; p++)
            if (*p == L'\\') name = p + 1;
        if (g_settings.showToast)
            NotifyShow(Notification{ r.saved ? L"Copied and saved" : L"Copied to clipboard", r.saved ? name : nullptr, image, file });
        if (g_settings.playSound) PlayDoneSound(true);
        return;
    }
    wchar_t text[1025];
    if (copied) {
        wsprintfW(text, L"%s\n%s", r.path, ErrorText((DWORD)r.error));
        ShowError(Notification{ L"Copied, but not saved", text, image, nullptr });
    } else if (r.saved) {
        wsprintfW(text, r.rescued ? L"%s The screenshot is in %s" : L"%s The file is %s", why, r.path);
        ShowError(Notification{ L"Saved, but not copied", text, image, file });
    } else {
        wsprintfW(text, L"%s It was not saved either: %s", why, ErrorText((DWORD)r.error));
        ShowError(Notification{ L"The screenshot is lost", text, nullptr, nullptr });
    }
}

// Cuts sel out of the frames and draws the annotations on it. When a shape cannot be drawn, nothing leaves: the
// picture could show what a mosaic was meant to hide.
static bool MakePicture(const MonitorFrame* frames, int count, const OverlayResult& r, Image* img)
{
    const RECT& sel = r.selection;
    const wchar_t* title = L"Screenshot not copied or saved";
    if (!FramesCrop(frames, count, sel, img)) {
        NotifyUser(title, L"There is not enough memory.");
        return false;
    }
    if (RenderShapes(r.shapes, r.shapeCount, img, POINT{ sel.left, sel.top })) return true;
    ImageFree(img);
    NotifyUser(title, L"An annotation could not be drawn, and what you hid could have been readable.");
    return false;
}

// Every way to finish copies; these also save to the folder.
static bool Saves(OverlayAction action)
{
    return action == OVERLAY_SAVE || action == OVERLAY_SAVE_AS || g_settings.autoSave || (g_settings.onConfirm & ACTION_SAVE);
}

// What the export inside the overlay needs (Save As, Copy that keeps the overlay open).
struct ExportCtx {
    const MonitorFrame* frames;
    int count;
    SYSTEMTIME time;
    AppState* state;
};

static bool ExportNow(OverlayAction action, const OverlayResult* now, void* p)
{
    ExportCtx* c = (ExportCtx*)p;
    WaitForSingleObject(CaptureOthers(), INFINITE);
    const Settings& s = g_settings;
    const RECT sel = now->selection;
    Image img;
    if (!MakePicture(c->frames, c->count, *now, &img)) return false;
    NameTokens tokens = { c->time, ModeName(now->mode), FramesBestMonitor(c->frames, c->count, sel) };
    if (action != OVERLAY_SAVE_AS) {
        FinishStart(&img, &s, Saves(action), nullptr, tokens, Finished);
        return false;
    }
    wchar_t folder[MAX_PATH] = L"", path[MAX_PATH];
    if (s.saveAsRememberLastFolder) lstrcpynW(folder, c->state->saveAsFolder, MAX_PATH);
    POINT center = { (sel.left + sel.right) / 2, (sel.top + sel.bottom) / 2 };
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SaveAsResult r = SaveAsDialog(OverlayWindowAt(center), s, img, tokens, folder, path);
    if (SUCCEEDED(co)) CoUninitialize();
    LogDebug(L"save as: %s", r == SAVEAS_SAVED ? L"saved" : r == SAVEAS_CANCELLED ? L"cancelled" : L"failed");
    if (r != SAVEAS_SAVED) {
        ImageFree(&img);
        return false;
    }
    if (s.saveAsRememberLastFolder) lstrcpynW(c->state->saveAsFolder, folder, MAX_PATH);
    FinishStart(&img, &s, false, path, tokens, Finished);   // a saved screenshot is always on the clipboard too
    return s.closeAfterSave;
}

// --standby: Lited keeps one capture process waiting, so a capture is never a brand-new process.
// Task Manager shows a process seen in its first moments as a loose "LiteShell.exe" row outside the LiteShell
// group, and the capture freezes the screen in exactly those moments. False: Lited is gone, so exit.
static bool WaitForGo(DWORD lited)
{
    wchar_t name[64];
    wsprintfW(name, LITESNIP_STANDBY_EVENT_FMT, lited);
    HANDLE wait[2] = { OpenEventW(SYNCHRONIZE, FALSE, name), OpenProcess(SYNCHRONIZE, FALSE, lited) };
    if (!wait[0] || !wait[1]) return false;
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);   // idle at well under 1 MB
    return WaitForMultipleObjects(2, wait, FALSE, INFINITE) == WAIT_OBJECT_0;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    LiteSetAppId();   // groups this capture with Lited in Task Manager
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const wchar_t* settingsOverride = nullptr;
    long long t0 = 0;
    DWORD lited = 0;
    for (int i = 1; argv && i + 1 < argc; i++) {
        if (!lstrcmpiW(argv[i], L"--t0")) t0 = _wtoi64(argv[++i]);
        else if (!lstrcmpiW(argv[i], L"--settings")) settingsOverride = argv[++i];
        else if (!lstrcmpiW(argv[i], L"--standby")) lited = (DWORD)_wtoi(argv[++i]);
    }
    const bool paths = PathsInit(settingsOverride);   // before the wait: it asks the shell and takes a while
    if (lited && !WaitForGo(lited)) return 0;
    LARGE_INTEGER tMain, freq;
    QueryPerformanceCounter(&tMain);
    QueryPerformanceFrequency(&freq);
    if (!t0) t0 = tMain.QuadPart;   // Lited logs its own time when it wakes a waiting capture
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    HANDLE lock = CaptureLock();
    if (!lock) return 0;   // a second press while a capture is open does nothing
    if (!paths) {
        NotifyUser(L"No screenshot", L"The AppData folder was not found.");
        return 1;
    }

    // Lited already reports settings problems; here invalid values just use defaults.
    Settings& s = g_settings;
    SettingsDefaults(&s);
    IniDoc doc;
    IniInit(&doc);
    if (IniLoadFile(&doc, PathSettingsFile()) == INI_OK) {
        SettingsReport rep;
        SettingsLoad(&s, &doc, &rep);
    }
    IniFree(&doc);
    LogSetLevel(s.logLevel);

    SYSTEMTIME now;
    GetLocalTime(&now);
    static MonitorFrame frames[kMaxMonitors];
    int first;
    int count = CaptureStart(frames, kMaxMonitors, s.includeCursor, &first);
    if (count == 0) {
        NotifyUser(L"No screenshot", L"The screen could not be captured.");
        return 1;
    }

    // The window list is built before the overlay exists, so the overlay is never in it.
    static WindowItem windows[kMaxWindows];
    RECT bounds = {};
    for (int i = 0; i < count; i++) UnionRect(&bounds, &bounds, &frames[i].rc);
    int windowCount = WindowsEnumerate(windows, kMaxWindows, bounds);

    AppState state = LoadState();
    AppState current = state;   // Save As updates the folder while the overlay is open
    int startMode = s.rememberLastMode && state.lastMode >= 0 ? state.lastMode : s.defaultMode;
    ExportCtx ctx = { frames, count, now, &current };
    OverlayInput oin = { frames, count, windows, windowCount, &s, startMode, state.customColor, ExportNow, &ctx, state.text };
    if (oin.textStyle.size <= 0) oin.textStyle.size = s.fontSize;
    // shortcut: shows nothing until every monitor is there. Give the overlay CaptureWaitFirst, first and CaptureOthers() instead once it takes them
    WaitForSingleObject(CaptureOthers(), INFINITE);
    int kept = 0;
    for (int i = 0; i < count; i++)
        if (frames[i].img.px) frames[kept++] = frames[i];
    oin.count = ctx.count = count = kept;
    OverlayResult res = {};
    g_overlayOpen = true;
    OverlayAction action = count ? OverlayRun(&oin, &res) : OVERLAY_FAILED;
    g_overlayOpen = false;
    WaitForSingleObject(CaptureOthers(), INFINITE);   // it writes into frames, and the user can be fast
    OverlayReleaseGraphics();
    if (action == OVERLAY_FAILED) NotifyUser(L"No screenshot", L"The screen could not be captured.");

    // OVERLAY_SAVE_AS only arrives here without an export callback; it then saves to the folder.
    const RECT sel = res.selection;
    if (action == OVERLAY_CONFIRM || action == OVERLAY_COPY || action == OVERLAY_SAVE || action == OVERLAY_SAVE_AS) {
        NameTokens tokens = { now, ModeName(res.mode), FramesBestMonitor(frames, count, sel) };
        Image img;
        if (MakePicture(frames, count, res, &img)) FinishStart(&img, &s, Saves(action), nullptr, tokens, Finished);
    }
    OverlayDestroy();
    CaptureUnlock(lock);   // the next capture may start

    LogDebug(L"qpc: go %I64d, shown %I64d", t0, res.shown.QuadPart);
    LogDebug(L"timing: spawn %u ms, overlay visible %u ms after the hotkey (%u ms after main), foreground step %d",
             Ms(t0, tMain.QuadPart, freq.QuadPart), Ms(t0, res.shown.QuadPart, freq.QuadPart),
             Ms(tMain.QuadPart, res.shown.QuadPart, freq.QuadPart), res.foregroundStep);
    LogDebug(L"modes: start %s, end %s", ModeName(startMode), ModeName(res.mode));
    // Paint cost in microseconds, after the first frame: hover, drag and drawing repaints.
    LogDebug(L"paint: %d paints, %u us average, %u us max, %d shapes", res.paints,
             res.paints ? (unsigned)(res.paintTicks * 1000000 / freq.QuadPart / res.paints) : 0,
             (unsigned)(res.paintMaxTicks * 1000000 / freq.QuadPart), res.shapeCount);
    for (int i = 0; i < count; i++)
        LogDebug(L"monitor %d: %d,%d %dx%d, %u dpi%s%s", i + 1, frames[i].rc.left, frames[i].rc.top, frames[i].img.w,
                 frames[i].img.h, frames[i].dpi, frames[i].primary ? L", primary" : L"", frames[i].hdrWhite > 0 ? L", HDR" : L"");
    FramesFree(frames, count);
    if (action != OVERLAY_FAILED) {
        AppState next = current;
        if (s.rememberLastMode && res.mode != startMode) next.lastMode = res.mode;
        next.customColor = res.customColor;
        next.text = res.textStyle;
        SaveState(state, next);
    }
    FinishWait();
    PROCESS_MEMORY_COUNTERS pmc = { sizeof(pmc) };
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        LogDebug(L"exit: action %d, selection %d,%d %dx%d, peak commit %lu KB, peak working set %lu KB", (int)action, sel.left, sel.top,
                 sel.right - sel.left, sel.bottom - sel.top, (unsigned long)(pmc.PeakPagefileUsage / 1024),
                 (unsigned long)(pmc.PeakWorkingSetSize / 1024));
    return action == OVERLAY_FAILED ? 1 : 0;
}