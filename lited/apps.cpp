#include "apps.h"
#include <shellapi.h>
#include "common/log.h"
#include "common/paths.h"
#include "ini_values.h"
#include <strsafe.h>

static HANDLE g_start;   // LiteStart.exe, watched for its exit

static bool ReadEnabled(const wchar_t* file, bool fallback)
{
    wchar_t path[MAX_PATH];
    if (!ExpandEnvironmentStringsW(file, path, MAX_PATH)) return fallback;
    IniDoc d;
    IniInit(&d);
    bool on = fallback;
    if (IniLoadFile(&d, path) == INI_OK) IniGetBool(&d, L"general", L"enabled", &on);
    IniFree(&d);
    return on;
}

bool AppsInstalled(const wchar_t* folder)
{
    wchar_t exe[MAX_PATH];
    StringCchPrintfW(exe, _countof(exe), L"%s\\%s\\LiteShell.exe", PathExeDir(), folder);
    return GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES;
}

// An app left out in setup is off, whatever its settings.ini says.
bool AppsStartEnabled() { return AppsInstalled(L"LiteStart") && ReadEnabled(L"%APPDATA%\\LiteStart\\settings.ini", false); }
bool AppsTaskbarEnabled() { return AppsInstalled(L"LiteBar") && ReadEnabled(L"%APPDATA%\\LiteBar\\settings.ini", false); }

// Sets [general] enabled in %APPDATA%\<app>\settings.ini, keeping every other line. onlyIfUnset: leave a value already there.
static bool WriteEnabled(const wchar_t* app, bool on, bool onlyIfUnset)
{
    wchar_t dir[MAX_PATH], path[MAX_PATH], have[8];
    StringCchPrintfW(path, _countof(path), L"%%APPDATA%%\\%s", app);
    if (!ExpandEnvironmentStringsW(path, dir, MAX_PATH)) return false;
    StringCchPrintfW(path, _countof(path), L"%s\\settings.ini", dir);
    IniDoc d;
    IniInit(&d);
    IniLoadResult r = IniLoadFile(&d, path);
    bool ok = r == INI_OK || r == INI_MISSING;
    if (ok && !(onlyIfUnset && IniGet(&d, L"general", L"enabled", have, 8)))
        ok = PathEnsureDir(dir) && IniSetBool(&d, L"general", L"enabled", on) && IniSaveFile(&d, path);
    IniFree(&d);
    return ok;
}

bool AppsSetTaskbarEnabled(bool on) { return WriteEnabled(L"LiteBar", on, false); }

bool AppsDefault(const wchar_t* key, bool* on)
{
    wchar_t path[MAX_PATH];
    StringCchPrintfW(path, _countof(path), L"%s\\defaults.ini", PathExeDir());
    IniDoc d;
    IniInit(&d);
    const bool found = IniLoadFile(&d, path) == INI_OK && IniGetBool(&d, L"apps", key, on);
    IniFree(&d);
    return found;
}

void AppsSeedDefaults()
{
    wchar_t path[MAX_PATH];
    StringCchPrintfW(path, _countof(path), L"%s\\defaults.ini", PathExeDir());
    IniDoc d;
    IniInit(&d);
    if (IniLoadFile(&d, path) == INI_OK) {
        bool on;
        if (IniGetBool(&d, L"apps", L"litestart", &on)) WriteEnabled(L"LiteStart", on, true);
        if (IniGetBool(&d, L"apps", L"litebar", &on)) WriteEnabled(L"LiteBar", on, true);
    }
    IniFree(&d);
}

static bool Spawn(const wchar_t* exeName, const wchar_t* args, HANDLE* process, DWORD* pid)
{
    wchar_t exe[MAX_PATH], cmd[MAX_PATH * 2];
    StringCchPrintfW(exe, _countof(exe), L"%s\\%s", PathExeDir(), exeName);
    StringCchPrintfW(cmd, _countof(cmd), L"\"%s\" %s", exe, args);
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_FORCEOFFFEEDBACK;   // no busy pointer while a slider in the Hub changes the taskbar
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, PathExeDir(), &si, &pi)) {
        LogError(L"could not start %s (error %lu)", cmd, GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    if (pid) *pid = pi.dwProcessId;
    if (process) *process = pi.hProcess;
    else CloseHandle(pi.hProcess);
    LogDebug(L"started %s, pid %lu", cmd, pi.dwProcessId);
    return true;
}

bool AppsStartLaunch(const wchar_t* args)
{
    if (g_start && WaitForSingleObject(g_start, 0) == WAIT_TIMEOUT) return true;
    if (g_start) CloseHandle(g_start), g_start = nullptr;
    if (HWND menu = FindWindowW(L"LiteStart.Menu", nullptr)) {   // already running: watch that one
        DWORD pid = 0;
        GetWindowThreadProcessId(menu, &pid);
        g_start = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pid);
        LogDebug(L"LiteStart already running, pid %lu, adopted", pid);
        return g_start != nullptr;
    }
    wchar_t full[128];
    StringCchPrintfW(full, _countof(full), L"-child %s", args);
    DWORD pid = 0;
    if (!Spawn(L"LiteStart\\LiteShell.exe", full, &g_start, &pid)) return false;
    AllowSetForegroundWindow(pid);   // -show opens the menu, which needs the focus
    return true;
}

HANDLE AppsStartProcess() { return g_start; }

bool AppsStartExited()
{
    DWORD code = 0;
    GetExitCodeProcess(g_start, &code);
    CloseHandle(g_start);
    g_start = nullptr;
    const bool crashed = code >= 0xC0000000u;   // NTSTATUS errors and 0xE06D7363, an unhandled C++ exception; a normal exit is 0
    LogDebug(L"LiteStart exited, code 0x%08lX%s", (unsigned long)code, crashed ? L" (crash)" : L"");
    return crashed;
}

bool AppsStartCommand(LiteStartCommand cmd)
{
    static UINT msg = 0;
    if (!msg) msg = RegisterWindowMessageW(LITESTART_COMMAND_MESSAGE);
    HWND menu = FindWindowW(LITESTART_MENU_CLASS, nullptr);
    return menu && PostMessageW(menu, msg, cmd, 0);
}

void AppsStartEndHung()
{
    HWND menu = FindWindowW(L"LiteStart.Menu", nullptr);
    if (!g_start || !menu || !IsHungAppWindow(menu)) return;
    DWORD_PTR r;
    if (SendMessageTimeoutW(menu, WM_NULL, 0, 0, SMTO_NORMAL, 1000, &r)) return;   // it was only busy
    LogError(L"LiteStart does not answer, ending it");
    TerminateProcess(g_start, 1);
    WaitForSingleObject(g_start, 2000);
}

bool AppsTaskbarRun(const wchar_t* args)
{
    wchar_t full[128];
    StringCchPrintfW(full, _countof(full), L"%s --lited", args);
    return Spawn(L"LiteBar\\LiteShell.exe", full, nullptr, nullptr);
}

bool AppsTaskbarApply()
{
    if (HWND tap = FindWindowW(LITEBAR_TAP_WINDOW_CLASS, nullptr))
        if (PostMessageW(tap, LITEBAR_TAP_APPLY_MSG, 0, 0)) return true;
    return AppsTaskbarRun(L"--apply");
}
