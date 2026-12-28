// Lited.exe: the LiteShell supervisor. It answers LiteSnip's
// control contract (docs/INTEGRATION.md in apps/litesnip).
//
// One thread, one hidden top-level window, blocked in MsgWaitForMultipleObjects. No polling.
// It owns the one tray icon and the one start-with-Windows entry ("LiteShell", present while any
// app is on), arms LiteSnip's capture hotkey (hotkey.h), keeps LiteStart.exe running as its child (started
// again after a crash), and runs TaskbarLite.exe --apply at start and after Explorer restarts.
// Children (LiteStart, captures, TaskbarLite) group under "LiteShell" in Task Manager.
//
// Command line:
//   Lited.exe                     normal start
//   Lited.exe --quit              ask a running Lited to exit, wait up to 5 s
//   Lited.exe --uninstall         quit a running Lited and remove the Run value
//   Lited.exe --settings <path>   use another LiteSnip settings.ini (development and tests)
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <windowsx.h>
#include "common/log.h"
#include "common/paths.h"
#include "common/protocol.h"
#include "common/settings.h"
#include "appearance.h"
#include "apps.h"
#include "appid.h"
#include "crashes.h"
#include "hotkey.h"
#include "startup.h"
#include "tray.h"
#include "resource_ids.h"
#include "version.h"
#include <strsafe.h>

struct DaemonState {
    HINSTANCE inst;
    HWND hwnd;
    HANDLE instanceMutex;
    UINT commandMsg;
    UINT taskbarCreatedMsg;
    Settings settings;
    bool settingsWarning;
    bool hotkeyActive;
    int lastError;
    HANDLE capture;      // the newest LiteSnip.exe, watched for a crash; null when none
    HANDLE standby;      // a capture process waiting for goEvent; null when none
    DWORD standbyPid;
    HANDLE goEvent;      // LITESNIP_STANDBY_EVENT_FMT with this pid
    UINT openStartMsg;   // LITED_OPEN_START_MESSAGE from LiteHook.dll
    UINT snipMsg;        // LITED_SNIP_MESSAGE from LiteHook.dll
    ULONGLONG started;
    DWORD explorer;      // process id of the Explorer that got LiteBar's look

    CrashHistory startCrashes;
    bool startGaveUp;    // it crashed too often; the user was told
    bool startStopping;  // told to turn off and exit
    bool startAgain;     // turned on again before it was gone
    HANDLE startSettings;// change in LiteStart's settings folder, while an admin prompt decides about turning it on

    bool applyPending;   // kTaskbarApplyTimer is running
    int notifyPage;      // where a click on the last notification leads
    int hubPage;         // the Hub that is starting now, and since when
    ULONGLONG hubStarted;
    wchar_t tip[128];    // the tray icon's tooltip
    LRESULT status;      // what the watcher was last told
    HWND watcher;        // the Hub's window (LITED_CMD_WATCH)
};
static DaemonState g;

static const wchar_t kTitle[] = L"LiteShell";
static const int kAnyPage = -1;   // the Hub stays where it is
static const UINT_PTR kStartRetryTimer = 1;
static const UINT_PTR kTaskbarApplyTimer = 2;
static const UINT_PTR kStandbyTimer = 3;

// ---- helpers ----

// page: what a click on it opens (LiteHubPage).
static void Notify(DWORD flags, int page, const wchar_t* fmt, ...)
{
    wchar_t text[1025];   // bounded by StringCchVPrintfW
    va_list a;
    va_start(a, fmt);
    StringCchVPrintfW(text, _countof(text), fmt, a);
    va_end(a);
    if (flags == NIIF_ERROR || flags == NIIF_WARNING) LogError(L"%s", text);
    g.notifyPage = page;
    TrayBalloon(g.hwnd, flags, kTitle, text);
}

static LRESULT Status();

// After anything that can change the status: brings the tooltip up to date and tells the Hub.
static void StatusChanged()
{
    const LRESULT status = Status();
    wchar_t tip[128] = L"LiteShell";
    if (g.settings.enabled && !g.hotkeyActive) {
        StringCchPrintfW(tip, _countof(tip), L"LiteShell\n%s is not available", g.settings.hotkeyText);
    } else if (g.startGaveUp && !(status & LITED_STATUS_START_RUNNING)) {
        StringCchCatW(tip, _countof(tip), L"\nStart keeps closing");
    } else {
        const wchar_t* sep = L"\nRunning: ";
        const struct { LRESULT flag; const wchar_t* name; } apps[] = {
            { LITED_STATUS_START_RUNNING, L"Start" }, { LITED_STATUS_TASKBAR_ENABLED, L"Taskbar" }, { LITESNIP_STATUS_ENABLED, L"Screenshots" } };
        for (const auto& app : apps)
            if (status & app.flag) {
                StringCchCatW(tip, _countof(tip), sep);
                StringCchCatW(tip, _countof(tip), app.name);
                sep = L", ";
            }
    }
    if (lstrcmpW(tip, g.tip)) {
        StringCchCopyW(g.tip, _countof(g.tip), tip);
        TraySet(g.hwnd, tip);
    }
    if (status == g.status) return;
    g.status = status;
    if (g.watcher && !PostMessageW(g.watcher, RegisterWindowMessageW(LITED_CHANGED_MESSAGE), (WPARAM)status, 0))
        g.watcher = nullptr;   // the Hub is gone
}

static void TrimWorkingSet()
{
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

// ---- settings ----

// Creates settings.ini from the embedded settings.default.ini if it does not exist.
static bool EnsureSettingsFile()
{
    const wchar_t* path = PathSettingsFile();
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return true;
    DWORD e = GetLastError();
    if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) return false;
    if (!PathEnsureDir(PathSettingsDir())) return false;

    HRSRC res = FindResourceW(g.inst, MAKEINTRESOURCEW(IDR_DEFAULT_SETTINGS), RT_RCDATA);
    HGLOBAL mem = res ? LoadResource(g.inst, res) : nullptr;
    const void* data = mem ? LockResource(mem) : nullptr;
    DWORD size = res ? SizeofResource(g.inst, res) : 0;
    if (!data || !size) return false;

    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_EXISTS;
    DWORD written = 0;
    BOOL ok = WriteFile(f, data, size, &written, nullptr) && written == size;
    CloseHandle(f);
    if (!ok) DeleteFileW(path);
    LogDebug(L"created %s from defaults", path);
    return ok != FALSE;
}

static void EnsureStandby();

static void ArmHotkey()
{
    HotkeyDisarm(g.hwnd);
    g.hotkeyActive = false;
    if (!g.settings.enabled) return;

    const HotkeySpec* hk = &g.settings.hotkey;
    bool snip = IsWindowsSnipHotkey(hk);
    DWORD err = 0;
    HotkeyArmResult r = HotkeyArm(g.hwnd, hk, snip && g.settings.takeoverWindowsHandler, &err);
    if (r == ARM_OK) {
        g.hotkeyActive = true;
        LogDebug(L"hotkey %s armed (%s)", g.settings.hotkeyText, HotkeyHow());
    } else if (r == ARM_HOOK_FAILED) {
        g.lastError = LITESNIP_ERR_HOOK_FAILED;
        Notify(NIIF_ERROR, LITE_PAGE_SCREENSHOTS, L"%s could not be taken from Windows (error %lu). Choose Restart in the LiteShell menu to try again.",
               g.settings.hotkeyText, err);
    } else {
        // When LiteStart is enabled, LiteHook.dll will post LITED_SNIP_MESSAGE as soon as it hooks Explorer; don't alarm on startup.
        if (snip && g.settings.takeoverWindowsHandler && AppsStartEnabled()) {
            LogDebug(L"waiting for LiteHook.dll in Explorer to forward %s", g.settings.hotkeyText);
            return;
        }
        g.lastError = LITESNIP_ERR_HOTKEY_TAKEN;
        if (snip)
            Notify(NIIF_WARNING, LITE_PAGE_SCREENSHOTS, L"Windows uses Win+Shift+S. Enable Start (no global key hook), or choose another shortcut.");
        else
            Notify(NIIF_WARNING, LITE_PAGE_SCREENSHOTS, L"Another program uses %s. Close it, or choose another shortcut.", g.settings.hotkeyText);
    }
}

// Who delivers Win+Shift+S changes when LiteHook.dll comes to Explorer or leaves it, and when Explorer restarts.
static void RearmSnipKey()
{
    if (g.settings.enabled && g.settings.takeoverWindowsHandler && IsWindowsSnipHotkey(&g.settings.hotkey)) ArmHotkey();
}

static void ApplyStartup();

// Reads settings.ini and applies everything. lastError ends as the most recent problem.
static void LoadAndApply()
{
    g.lastError = LITESNIP_ERR_NONE;
    g.settingsWarning = false;
    SettingsDefaults(&g.settings);

    if (!EnsureSettingsFile()) {
        g.lastError = LITESNIP_ERR_SETTINGS_WRITE;
        g.settingsWarning = true;
        Notify(NIIF_WARNING, LITE_PAGE_SCREENSHOTS, L"The screenshot settings could not be created, so the defaults are used: %s", PathSettingsFile());
    }

    IniDoc doc;
    IniInit(&doc);
    IniLoadResult lr = IniLoadFile(&doc, PathSettingsFile());
    if (lr == INI_OK) {
        SettingsReport rep;
        SettingsLoad(&g.settings, &doc, &rep);
        LogSetLevel(g.settings.logLevel);
        if (rep.invalidCount) {
            g.lastError = LITESNIP_ERR_SETTINGS_INVALID;
            g.settingsWarning = true;
            Notify(NIIF_WARNING, LITE_PAGE_SCREENSHOTS, L"Some screenshot settings are not valid, so their defaults are used. The first one is %s", rep.firstInvalid);
        }
        if (g.settings.schemaVersion > LITESNIP_SCHEMA_VERSION) {
            g.lastError = LITESNIP_ERR_SETTINGS_NEWER;
            g.settingsWarning = true;
            Notify(NIIF_WARNING, LITE_PAGE_SYSTEM, L"The screenshot settings come from a newer LiteShell. Update LiteShell to use all of them.");
        }
    } else if (lr != INI_MISSING) {
        g.lastError = LITESNIP_ERR_SETTINGS_UNREADABLE;
        g.settingsWarning = true;
        Notify(NIIF_WARNING, LITE_PAGE_SCREENSHOTS, L"The screenshot settings could not be read%s, so the defaults are used.",
               lr == INI_BAD_ENCODING ? L" (the file is not UTF-8)" : L"");
    }
    IniFree(&doc);
    if (!AppsInstalled(L"LiteSnip")) g.settings.enabled = false;   // left out in setup; settings.ini keeps its value
    LogSetLevel(g.settings.logLevel);
    LogDebug(L"settings loaded from %s", PathSettingsFile());

    ApplyStartup();
    ArmHotkey();
    EnsureStandby();
    StatusChanged();
}

// The one Run value exists while any app is on. LiteSnip's start_with_windows is not used here.
static void ApplyStartup()
{
    if (!StartupApply(g.settings.enabled || AppsStartEnabled() || AppsTaskbarEnabled())) {
        g.lastError = LITESNIP_ERR_STARTUP_KEY;
        Notify(NIIF_WARNING, LITE_PAGE_SYSTEM, L"LiteShell could not change whether it starts when you sign in.");
    }
}

// Writes [general] enabled to settings.ini, keeping every other line, then applies it.
static void SetEnabled(bool on)
{
    g.settings.enabled = on;
    IniDoc doc;
    IniInit(&doc);
    IniLoadResult lr = IniLoadFile(&doc, PathSettingsFile());
    bool saved = (lr == INI_OK || lr == INI_MISSING) && PathEnsureDir(PathSettingsDir())
              && IniSet(&doc, L"general", L"enabled", on ? L"true" : L"false")
              && IniSaveFile(&doc, PathSettingsFile());
    IniFree(&doc);
    if (!saved) {
        g.lastError = LITESNIP_ERR_SETTINGS_WRITE;
        Notify(NIIF_WARNING, LITE_PAGE_SCREENSHOTS, L"Screenshots are %s, but that could not be saved. It lasts until LiteShell restarts.", on ? L"on" : L"off");
    }
    ApplyStartup();
    ArmHotkey();
    EnsureStandby();
    StatusChanged();
}

static LRESULT Status()
{
    LRESULT flags = LITESNIP_STATUS_RUNNING;
    if (g.settings.enabled) flags |= LITESNIP_STATUS_ENABLED;
    if (g.hotkeyActive) flags |= LITESNIP_STATUS_HOTKEY_ACTIVE;
    if (HotkeyTakenOver()) flags |= LITESNIP_STATUS_TAKEOVER_ACTIVE;
    if (g.settingsWarning) flags |= LITESNIP_STATUS_SETTINGS_WARNING;
    if (StartupIsRegistered()) flags |= LITESNIP_STATUS_STARTUP_REGISTERED;
    if (AppsStartEnabled()) flags |= LITED_STATUS_START_ENABLED;
    if (AppsStartProcess()) flags |= LITED_STATUS_START_RUNNING;
    if (AppsTaskbarEnabled()) flags |= LITED_STATUS_TASKBAR_ENABLED;
    return flags | ((LRESULT)(g.lastError & 0xFFFF) << 16);
}

// ---- capture spawn ----

// Starts LiteSnip\LiteShell.exe with args (plus --settings when overridden). Null on failure.
static HANDLE SpawnCapture(const wchar_t* args, DWORD* pid)
{
    wchar_t exe[MAX_PATH], cmd[MAX_PATH * 3];
    StringCchPrintfW(exe, _countof(exe), L"%s\\LiteSnip\\LiteShell.exe", PathExeDir());
    StringCchPrintfW(cmd, _countof(cmd), L"\"%s\" %s", exe, args);
    if (PathSettingsOverridden()) {
        StringCchCatW(cmd, _countof(cmd), L" --settings \"");
        StringCchCatW(cmd, _countof(cmd), PathSettingsFile());
        StringCchCatW(cmd, _countof(cmd), L"\"");
    }
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_FORCEOFFFEEDBACK;   // no busy pointer over the open capture
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, PathExeDir(), &si, &pi)) {
        DWORD err = GetLastError();
        g.lastError = LITESNIP_ERR_SPAWN_FAILED;
        Notify(NIIF_ERROR, LITE_PAGE_SYSTEM, L"Screenshots could not start (error %lu). Installing LiteShell again repairs them.", err);
        return nullptr;
    }
    CloseHandle(pi.hThread);
    *pid = pi.dwProcessId;
    return pi.hProcess;
}

// While LiteSnip is on, one capture process waits for the hotkey (WaitForGo in the capture's main.cpp), so
// Task Manager has long grouped it under LiteShell when a capture starts. It idles at well under 1 MB.
static void EnsureStandby()
{
    if (g.standby && (!g.settings.enabled || WaitForSingleObject(g.standby, 0) != WAIT_TIMEOUT)) {
        if (!g.settings.enabled) TerminateProcess(g.standby, 0);   // it holds nothing yet
        CloseHandle(g.standby);
        g.standby = nullptr;
    }
    if (!g.settings.enabled || g.standby) return;
    if (!g.goEvent) {
        wchar_t name[64];
        StringCchPrintfW(name, _countof(name), LITESNIP_STANDBY_EVENT_FMT, GetCurrentProcessId());
        if (!(g.goEvent = CreateEventW(nullptr, FALSE, FALSE, name))) return;
    }
    wchar_t args[32];
    StringCchPrintfW(args, _countof(args), L"--standby %lu", GetCurrentProcessId());
    g.standby = SpawnCapture(args, &g.standbyPid);
}

static void Trigger()
{
    LARGE_INTEGER pressed;
    QueryPerformanceCounter(&pressed);
    if (!g.settings.enabled) return;
    // A capture is already open: ignore the press (the capture process also checks).
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, LITESNIP_CAPTURE_MUTEX);
    if (m) {
        CloseHandle(m);
        LogDebug(L"hotkey pressed while a capture is open, ignored");
        return;
    }
    HANDLE process;
    DWORD pid;
    if (g.standby && WaitForSingleObject(g.standby, 0) == WAIT_TIMEOUT && SetEvent(g.goEvent)) {
        process = g.standby, pid = g.standbyPid;
        g.standby = nullptr;
    } else {
        wchar_t args[64];
        StringCchPrintfW(args, _countof(args), L"--capture --t0 %I64d", pressed.QuadPart);
        if (!(process = SpawnCapture(args, &pid))) return;
    }
    AllowSetForegroundWindow(pid);
    // The next one waits long before this capture frees its mutex, which nobody can wait on: a handle to it means it is taken.
    // Not at once, while this one grabs the screen. The event wakes only one process, so there is never a second overlay.
    SetTimer(g.hwnd, kStandbyTimer, 1000, nullptr);
    if (g.capture) CloseHandle(g.capture);   // an earlier one still saving its picture is no longer watched
    g.capture = process;
    LogDebug(L"capture started, pid %lu, qpc: pressed %I64d", pid, pressed.QuadPart);
}

// LiteSnip.exe ended. It reports its own failures (exit code 1); a crash cannot, so the
// daemon does: NTSTATUS error codes such as 0xC0000005, and 0xE06D7363 for a C++ exception. Killed processes (0xFFFFFFFF) are not crashes.
static void CaptureExited()
{
    DWORD code = 0;
    GetExitCodeProcess(g.capture, &code);
    CloseHandle(g.capture);
    g.capture = nullptr;
    EnsureStandby();
    if (code >= 0xC0000000u && code != 0xFFFFFFFFu) {
        g.lastError = LITESNIP_ERR_CAPTURE_CRASHED;
        Notify(NIIF_ERROR, LITE_PAGE_SCREENSHOTS, L"The screenshot tool closed unexpectedly (error 0x%08lX). The screenshot was not copied or saved.",
               (unsigned long)code);
        StatusChanged();
    } else {
        LogDebug(L"capture exited, code %lu", (unsigned long)code);
    }
}

// ---- tray menu actions ----

static bool StartSelf()
{
    wchar_t exe[MAX_PATH], cmd[MAX_PATH * 3];
    StringCchPrintfW(exe, _countof(exe), L"%s\\LiteShell.exe", PathExeDir());
    StringCchPrintfW(cmd, _countof(cmd), L"\"%s\"", exe);
    if (PathSettingsOverridden()) {
        StringCchCatW(cmd, _countof(cmd), L" --settings \"");
        StringCchCatW(cmd, _countof(cmd), PathSettingsFile());
        StringCchCatW(cmd, _countof(cmd), L"\"");
    }
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, PathExeDir(), &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// Closes LiteStart and waits for it, so the next Lited starts a fresh one as its own child.
static void CloseStart()
{
    HANDLE p = AppsStartProcess();
    HWND menu = FindWindowW(L"LiteStart.Menu", nullptr);
    if (menu) PostMessageW(menu, WM_CLOSE, 0, 0);
    if (p && menu) WaitForSingleObject(p, 3000);
}

// Restart = release everything, start a fresh daemon, exit.
static void Restart()
{
    HotkeyDisarm(g.hwnd);
    CloseStart();
    TrayRemove(g.hwnd);
    CloseHandle(g.instanceMutex);   // the new instance must be able to take it
    g.instanceMutex = nullptr;
    if (StartSelf()) {
        DestroyWindow(g.hwnd);
        return;
    }
    DWORD err = GetLastError();
    g.instanceMutex = CreateMutexW(nullptr, FALSE, LITESNIP_DAEMON_MUTEX);
    TraySet(g.hwnd);
    ArmHotkey();
    EnsureStandby();
    if (AppsStartEnabled()) AppsStartLaunch(L"");
    StatusChanged();
    Notify(NIIF_ERROR, LITE_PAGE_SYSTEM, L"LiteShell could not restart (error %lu). It keeps running.", err);
}

// Nothing restarts Lited, so it does that itself. Not in its first minute: a crash at start would come back forever.
static LONG WINAPI Crashed(EXCEPTION_POINTERS*)
{
    if (GetTickCount64() - g.started > 60000) {
        HotkeyDisarm(g.hwnd);
        TrayRemove(g.hwnd);
        CloseHandle(g.instanceMutex);
        StartSelf();
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static void HubExe(wchar_t (&exe)[MAX_PATH])
{
    StringCchPrintfW(exe, _countof(exe), L"%s\\Hub\\LiteShell.exe", PathExeDir());
}

// The window of an open Hub, or null.
static HWND FindHub()
{
    wchar_t want[MAX_PATH], exe[MAX_PATH];
    HubExe(want);
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"WinUIDesktopWin32WindowClass", nullptr)) != nullptr;) {
        DWORD pid = 0, n = MAX_PATH;
        GetWindowThreadProcessId(w, &pid);
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!p) continue;
        const bool ours = QueryFullProcessImageNameW(p, 0, exe, &n) && !lstrcmpiW(exe, want);
        CloseHandle(p);
        if (ours) return w;
    }
    return nullptr;
}

// Moves an open Hub to the page and brings it forward, else starts it there. page: a LiteHubPage or kAnyPage.
static void OpenHub(int page)
{
    static const wchar_t* const kNames[] = { L"home", L"appearance", L"start", L"taskbar", L"screenshots", L"system" };
    if (page < kAnyPage || page >= (int)_countof(kNames)) page = LITE_PAGE_HOME;
    if (HWND w = FindHub()) {
        if (page != kAnyPage) PostMessageW(w, RegisterWindowMessageW(LITE_HUB_PAGE_MESSAGE), page, 0);
        if (IsIconic(w)) ShowWindowAsync(w, SW_RESTORE);
        SetForegroundWindow(w);
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (now - g.hubStarted < 2000 && page == g.hubPage) return;   // a double click, or Enter on the icon, which Windows reports twice
    wchar_t exe[MAX_PATH], cmd[MAX_PATH + 40];
    HubExe(exe);
    StringCchPrintfW(cmd, _countof(cmd), page == kAnyPage ? L"\"%s\"" : L"\"%s\" --page %s", exe, page == kAnyPage ? L"" : kNames[page]);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, PathExeDir(), &si, &pi)) {
        Notify(NIIF_WARNING, LITE_PAGE_HOME, L"The LiteShell window could not open (error %lu).", GetLastError());
        return;
    }
    g.hubStarted = now;
    g.hubPage = page;
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

// ---- LiteStart ----

static void StopWatchingStartSettings()
{
    if (g.startSettings) FindCloseChangeNotification(g.startSettings);
    g.startSettings = nullptr;
}

// LiteStart writes its own on/off switch once its admin prompt is answered. Waiting for that write tells the Hub at once.
static void WatchStartSettings()
{
    wchar_t dir[MAX_PATH];
    if (g.startSettings || !ExpandEnvironmentStringsW(L"%APPDATA%\\LiteStart", dir, MAX_PATH) || !PathEnsureDir(dir)) return;
    g.startSettings = FindFirstChangeNotificationW(dir, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
    if (g.startSettings == INVALID_HANDLE_VALUE) g.startSettings = nullptr;
}

static void StartSettingsWritten()
{
    if (AppsStartEnabled()) StopWatchingStartSettings();
    else if (!FindNextChangeNotification(g.startSettings)) StopWatchingStartSettings();
    ApplyStartup();
    StatusChanged();
}

// LiteStart turns the stock Start menu off and on itself (it asks for admin), so Lited only
// starts it with -enable, or tells it to turn off and exit.
static void SetStart(bool on)
{
    const bool running = AppsStartProcess() && WaitForSingleObject(AppsStartProcess(), 0) == WAIT_TIMEOUT;
    g.startAgain = on && running && g.startStopping;
    if (on) {
        if (running) return;
        g.startCrashes = {};
        g.startGaveUp = false;
        const bool enabled = AppsStartEnabled();
        if (!enabled) WatchStartSettings();
        if (!AppsStartLaunch(enabled ? L"" : L"-enable")) {
            StopWatchingStartSettings();
            Notify(NIIF_ERROR, LITE_PAGE_SYSTEM, L"Start could not be turned on. Installing LiteShell again repairs it.");
        }
    } else {
        g.startStopping = AppsStartCommand(LITESTART_CMD_OFF);
        if (!g.startStopping && !AppsStartLaunch(L"-disable")) Notify(NIIF_ERROR, LITE_PAGE_START, L"Start could not be turned off.");
    }
}

static void SetTaskbar(bool on)
{
    if (!AppsSetTaskbarEnabled(on)) {
        Notify(NIIF_WARNING, LITE_PAGE_TASKBAR, L"The taskbar setting could not be saved.");
        return;
    }
    if (AppsInstalled(L"LiteBar")) AppsTaskbarRun(on ? L"--apply" : L"--off");   // --off gives Windows' look back
    ApplyStartup();
}

// A dragged slider in the Hub sends many: one run per 150 ms.
static void ApplyTaskbarSoon()
{
    if (!g.applyPending) g.applyPending = SetTimer(g.hwnd, kTaskbarApplyTimer, 150, nullptr) != 0;
}

static DWORD ExplorerPid()
{
    DWORD pid = 0;
    if (HWND bar = FindWindowW(L"Shell_TrayWnd", nullptr)) GetWindowThreadProcessId(bar, &pid);
    return pid;
}

// The tray menu stays short: every setting and on/off switch lives in the Hub.
static void OnTrayMenu(POINT at)
{
    wchar_t hub[MAX_PATH];
    HubExe(hub);
    const TrayItem items[] = {
        { IDM_HUB, 0, L"&LiteShell", L"", GetFileAttributesW(hub) == INVALID_FILE_ATTRIBUTES },
        { IDM_CAPTURE, 0xF406, L"Take &screenshot", g.hotkeyActive ? g.settings.hotkeyText : L"", !g.settings.enabled },
        { 0, 0, L"", L"" },
        { IDM_RESTART, 0xE72C, L"&Restart", L"" },
        { IDM_QUIT, 0xE711, L"E&xit", L"" },
    };
    switch (TrayMenu(g.hwnd, items, _countof(items), at)) {
    case IDM_HUB: OpenHub(kAnyPage); break;
    case IDM_CAPTURE: Trigger(); break;
    case IDM_RESTART: Restart(); return;
    case IDM_QUIT: SendMessageW(g.hwnd, WM_CLOSE, 0, 0); return;
    }
    TrimWorkingSet();   // the menu pulls in some pages; give them back
}

static void StartCrashed()
{
    const int wait = CrashDelay(&g.startCrashes, GetTickCount64());
    if (wait >= 0) {
        g.startGaveUp = false;
        SetTimer(g.hwnd, kStartRetryTimer, wait, nullptr);
    } else if (!g.startGaveUp) {   // said once; the Win key still starts it, and so does turning it on again
        g.startGaveUp = true;
        Notify(NIIF_ERROR, LITE_PAGE_START, L"Start keeps closing unexpectedly, so it stays closed for now. Select this message to turn it on again.");
    }
}

static void StartExited()
{
    const bool crashed = AppsStartExited(), again = g.startAgain;
    g.startStopping = g.startAgain = false;
    StopWatchingStartSettings();
    ApplyStartup();
    if (again) SetStart(true);
    else if (crashed && AppsStartEnabled()) StartCrashed();
    StatusChanged();
}

// ---- commands from Toolkit ----

static LRESULT DoCommand(WPARAM cmd, LPARAM arg)
{
    LogDebug(L"command %u", (unsigned)cmd);
    // These start programs. The answer is always 1, so the sender gets it before that.
    if (cmd >= LITED_CMD_START_ON && cmd <= LITED_CMD_APPEARANCE) ReplyMessage(1);
    switch (cmd) {
    case LITESNIP_CMD_RELOAD: LoadAndApply(); return 1;
    case LITESNIP_CMD_ENABLE: SetEnabled(true); return 1;
    case LITESNIP_CMD_DISABLE: SetEnabled(false); return 1;
    case LITESNIP_CMD_GET_STATUS: return Status();
    case LITESNIP_CMD_QUIT: PostMessageW(g.hwnd, WM_CLOSE, 0, 0); return 1;
    case LITESNIP_CMD_CAPTURE:
        if (!g.settings.enabled) return 0;
        ReplyMessage(1);
        Trigger();
        return 1;
    case LITED_CMD_START_ON: SetStart(true); return 1;
    case LITED_CMD_START_OFF: if (AppsStartEnabled()) SetStart(false); return 1;
    case LITED_CMD_START_SETTINGS: OpenHub(LITE_PAGE_START); return 1;
    case LITED_CMD_TASKBAR_ON: SetTaskbar(true); return 1;
    case LITED_CMD_TASKBAR_OFF: SetTaskbar(false); return 1;
    case LITED_CMD_TASKBAR_APPLY: ApplyTaskbarSoon(); return 1;
    case LITED_CMD_OPEN_HUB: OpenHub((int)arg); return 1;
    case LITED_CMD_APPEARANCE:   // Lited's menu reads it each time it opens
        AppsStartCommand(LITESTART_CMD_RELOAD);
        TraySet(g.hwnd);
        ApplyTaskbarSoon();
        return 1;
    case LITED_CMD_START_RELOAD: return AppsStartCommand(LITESTART_CMD_RELOAD);
    case LITED_CMD_START_RESET_USED: return AppsStartCommand(LITESTART_CMD_RESET_USED);
    case LITED_CMD_WATCH: g.watcher = IsWindow((HWND)arg) ? (HWND)arg : nullptr; return 1;
    case LITESNIP_CMD_GET_VERSION:
        return (LITESNIP_VERSION_MAJOR << 16) | (LITESNIP_VERSION_MINOR << 8) | LITESNIP_VERSION_PATCH;
    case LITESNIP_CMD_INTERNAL_ALREADY_RUNNING:
        Notify(NIIF_INFO, LITE_PAGE_HOME, L"LiteShell is already running. Its icon is next to the clock.");
        return 1;
    default: return 0;
    }
}

static LRESULT HandleCommand(WPARAM cmd, LPARAM arg)
{
    const LRESULT result = DoCommand(cmd, arg);
    if (cmd != LITESNIP_CMD_GET_STATUS) StatusChanged();
    return result;
}

// Error text from LiteSnip.exe. The payload is copied and terminated before use.
static LRESULT OnNotify(const COPYDATASTRUCT* cd)
{
    if (!cd->lpData || cd->cbData != sizeof(LiteSnipNotify)) return 0;
    LiteSnipNotify n;
    CopyMemory(&n, cd->lpData, sizeof(n));
    n.text[255] = 0;
    DWORD flags = n.level == LITESNIP_NOTIFY_ERROR ? NIIF_ERROR
                : n.level == LITESNIP_NOTIFY_WARNING ? NIIF_WARNING : NIIF_INFO;
    Notify(flags, LITE_PAGE_SCREENSHOTS, L"%s", n.text);
    return 1;
}

// ---- window ----

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g.commandMsg && msg) return HandleCommand(wp, lp);
    if (msg == g.taskbarCreatedMsg && msg) {   // Explorer restarted, or only the display scale changed
        TraySet(hwnd);
        RearmSnipKey();
        const DWORD explorer = ExplorerPid();
        if (explorer != g.explorer && AppsTaskbarEnabled()) AppsTaskbarRun(L"--apply");   // LiteStart hooks the new explorer itself
        g.explorer = explorer;
        StatusChanged();
        return 0;
    }
    if (msg == g.openStartMsg && msg) {   // the Win key found no LiteStart menu, or one that hangs
        if (AppsStartEnabled()) {
            AppsStartEndHung();
            AppsStartLaunch(L"-hooked -show");
            StatusChanged();
        }
        return 0;
    }
    if (msg == g.snipMsg && msg) {
        if (wp) Trigger();
        else RearmSnipKey(), StatusChanged();
        return 0;
    }
    if (LiteLookChanged(msg, wp, lp) || msg == WM_DISPLAYCHANGE || msg == WM_DPICHANGED) TraySet(hwnd);
    switch (msg) {
    case WM_TIMER:
        if (wp == kStartRetryTimer) {
            KillTimer(hwnd, kStartRetryTimer);
            if (AppsStartEnabled()) AppsStartLaunch(L"");
            StatusChanged();
        } else if (wp == kTaskbarApplyTimer) {
            KillTimer(hwnd, kTaskbarApplyTimer);
            g.applyPending = false;
            if (AppsTaskbarEnabled()) AppsTaskbarRun(L"--apply");
        } else if (wp == kStandbyTimer) {
            KillTimer(hwnd, kStandbyTimer);
            EnsureStandby();
        }
        return 0;
    case WM_HOTKEY:
        if (wp == LITESNIP_HOTKEY_ID) Trigger();
        return 0;
    case WM_LITESNIP_TRIGGER:
        Trigger();
        return 0;
    case WM_LITESNIP_TRAY:
        switch (LOWORD(lp)) {
        case NIN_SELECT: case NIN_KEYSELECT: OpenHub(kAnyPage); break;
        case WM_CONTEXTMENU: OnTrayMenu({ GET_X_LPARAM(wp), GET_Y_LPARAM(wp) }); break;
        case NIN_BALLOONUSERCLICK:
            if (g.startGaveUp && g.notifyPage == LITE_PAGE_START) SetStart(true), StatusChanged();
            else OpenHub(g.notifyPage);
            break;
        }
        return 0;
    case WM_MEASUREITEM:
        TrayMeasureItem((MEASUREITEMSTRUCT*)lp);
        return TRUE;
    case WM_DRAWITEM:
        TrayDrawItem((const DRAWITEMSTRUCT*)lp);
        return TRUE;
    case WM_COPYDATA: {
        const COPYDATASTRUCT* cd = (const COPYDATASTRUCT*)lp;
        if (cd->dwData == LITESNIP_CMD_INTERNAL_NOTIFY) return OnNotify(cd);
        return HandleCommand((WPARAM)cd->dwData, 0);
    }
    case WM_POWERBROADCAST:   // Windows can drop a keyboard hook that was slow while the PC woke up
        if (wp == PBT_APMRESUMEAUTOMATIC) RearmSnipKey();
        return TRUE;
    case WM_CLOSE:   // every way to quit ends here
        HotkeyDisarm(hwnd);
        CloseStart();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        HotkeyDisarm(hwnd);
        TrayRemove(hwnd);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// --quit: ask a running daemon to exit and wait for it.
static int QuitRunning()
{
    HWND hwnd = FindWindowW(LITESNIP_DAEMON_WINDOW_CLASS, nullptr);
    if (!hwnd) return 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
    DWORD_PTR result = 0;
    SendMessageTimeoutW(hwnd, RegisterWindowMessageW(LITESNIP_COMMAND_MESSAGE), LITESNIP_CMD_QUIT, 0,
                        SMTO_ABORTIFHUNG, 5000, &result);
    DWORD wait = p ? WaitForSingleObject(p, 5000) : WAIT_OBJECT_0;
    if (p) CloseHandle(p);
    return wait == WAIT_OBJECT_0 ? 0 : 1;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
    LiteSetAppId();
    g.inst = inst;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const wchar_t* settingsOverride = nullptr;
    bool quit = false, uninstall = false;
    for (int i = 1; argv && i < argc; i++) {
        if (!lstrcmpiW(argv[i], L"--quit")) quit = true;
        else if (!lstrcmpiW(argv[i], L"--uninstall")) uninstall = true;
        else if (!lstrcmpiW(argv[i], L"--settings") && i + 1 < argc) settingsOverride = argv[++i];
    }

    if (!PathsInit(settingsOverride)) {
        MessageBoxW(nullptr, L"LiteShell could not find its settings folder (%APPDATA%).", kTitle, MB_OK | MB_ICONERROR);
        return 1;
    }
    if (argv) LocalFree(argv);
    if (quit) return QuitRunning();
    if (uninstall) {
        // Settings and screenshots stay; the uninstaller asks about user data itself.
        int r = QuitRunning();
        return StartupApply(false) ? r : 1;
    }
    g.instanceMutex = CreateMutexW(nullptr, FALSE, LITESNIP_DAEMON_MUTEX);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(LITESNIP_DAEMON_WINDOW_CLASS, nullptr);
        DWORD_PTR r;
        if (other)
            SendMessageTimeoutW(other, RegisterWindowMessageW(LITESNIP_COMMAND_MESSAGE),
                                LITESNIP_CMD_INTERNAL_ALREADY_RUNNING, 0, SMTO_ABORTIFHUNG, 2000, &r);
        return 0;
    }

    g.commandMsg = RegisterWindowMessageW(LITESNIP_COMMAND_MESSAGE);
    g.taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
    g.openStartMsg = RegisterWindowMessageW(LITED_OPEN_START_MESSAGE);
    g.snipMsg = RegisterWindowMessageW(LITED_SNIP_MESSAGE);
    g.started = GetTickCount64();
    SetUnhandledExceptionFilter(Crashed);

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = LITESNIP_DAEMON_WINDOW_CLASS;
    // Hidden top-level window, not HWND_MESSAGE: message-only windows miss the
    // TaskbarCreated broadcast, and FindWindow does not see them.
    if (!RegisterClassW(&wc) ||
        !(g.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, LITESNIP_DAEMON_WINDOW_CLASS, kTitle, WS_POPUP,
                                   0, 0, 0, 0, nullptr, nullptr, inst, nullptr))) {
        MessageBoxW(nullptr, L"LiteShell could not start (window creation failed).", kTitle, MB_OK | MB_ICONERROR);
        return 1;
    }

    TraySet(g.hwnd);
    // First run for this user: the apps chosen in setup start out on (AppsSeedDefaults, defaults.ini).
    const bool firstShot = GetFileAttributesW(PathSettingsFile()) == INVALID_FILE_ATTRIBUTES;
    AppsSeedDefaults();
    if (AppsStartEnabled() && !AppsStartLaunch(L"")) Notify(NIIF_ERROR, LITE_PAGE_SYSTEM, L"Start could not open. Installing LiteShell again repairs it.");
    LoadAndApply();
    bool shotDefault;
    if (firstShot && AppsDefault(L"litesnip", &shotDefault) && !shotDefault && g.settings.enabled) SetEnabled(false);
    if (AppsTaskbarEnabled()) AppsTaskbarRun(L"--apply");
    g.explorer = ExplorerPid();
    StatusChanged();
    TrimWorkingSet();

    // Messages, plus LiteStart and the capture process while they run. Idle, this blocks with no CPU.
    MSG m;
    bool done = false;
    while (!done) {
        HANDLE wait[3];
        DWORD n = 0;
        const HANDLE start = AppsStartProcess();
        if (start) wait[n++] = start;
        if (g.capture) wait[n++] = g.capture;
        if (g.startSettings) wait[n++] = g.startSettings;
        DWORD r = MsgWaitForMultipleObjectsEx(n, wait, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (r < WAIT_OBJECT_0 + n) {
            const HANDLE signaled = wait[r - WAIT_OBJECT_0];
            if (signaled == start) StartExited();
            else if (signaled == g.capture) CaptureExited();
            else StartSettingsWritten();
            continue;
        }
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) {
                done = true;
                break;
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    if (g.capture) CloseHandle(g.capture);
    if (g.instanceMutex) CloseHandle(g.instanceMutex);
    return 0;
}
