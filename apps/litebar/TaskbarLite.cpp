// TaskbarLite.exe: LiteBar's engine, installed as LiteBar\LiteShell.exe. Lited runs it; it does its work and exits.
//
//   --apply    make the taskbar look like %APPDATA%\LiteBar\settings.ini says (also without any switch)
//   --off      put Windows' look back and take the DLL out of explorer
//   --probe    log what TaskbarLiteTap.dll sees in explorer, change nothing, leave again
//   --lited    who is asking; accepted, not needed
//
// The look itself is drawn by TaskbarLiteTap.dll inside explorer. This program loads it there with a message hook. When it
// is already there, it only gets a message.
//
// Crash guard: the record of a run (explorer's process) stays in the registry for 15 seconds. When that explorer crashes
// meanwhile, LiteBar turns itself off, so a look that breaks explorer cannot do it twice.
//
// Exit codes: 0 done, 2 an older DLL is in explorer until it restarts, 3 failed, 4 explorer crashed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <wchar.h>
#include "settings_ini.h"
#include "tap.h"

#define LOG(...) LogLine(LOG_FILE, __VA_ARGS__)
static const wchar_t kDll[] = L"TaskbarLiteTap.dll";

// ---- talking to the user, through Lited's tray icon

static void Notify(const wchar_t* text)
{
    LOG(L"told the user: %s", text);
    LiteSnipNotify n = { LITESNIP_NOTIFY_WITH_PAGE(LITESNIP_NOTIFY_WARNING, LITE_PAGE_TASKBAR) };
    lstrcpynW(n.text, text, _countof(n.text));
    COPYDATASTRUCT cd = { LITESNIP_CMD_INTERNAL_NOTIFY, sizeof n, &n };
    DWORD_PTR r;
#ifdef LITEBAR_TEST
    const HWND lited = FindWindowW(TAP_NAME(L"Lited"), nullptr);
#else
    const HWND lited = FindWindowW(LITESNIP_DAEMON_WINDOW_CLASS, nullptr);
#endif
    if (lited) SendMessageTimeoutW(lited, WM_COPYDATA, 0, (LPARAM)&cd, SMTO_ABORTIFHUNG, 5000, &r);
}

// ---- the crash guard

struct Record {
    DWORD pid;
    FILETIME started;
};
static const wchar_t kGuardKey[] = L"Software\\" TAP_NAME(L"Guard");   // volatile: gone after a sign-out, like the explorer it names

static bool SameRecord(const Record& a, const Record& b) { return a.pid == b.pid && !CompareFileTime(&a.started, &b.started); }

static Record RecordOf(HANDLE process)
{
    Record r = { GetProcessId(process) };
    FILETIME x, y, z;
    GetProcessTimes(process, &r.started, &x, &y, &z);
    return r;
}

static void WriteRecord(const Record* r)
{
    HKEY key;
    if (!r) RegDeleteKeyW(HKEY_CURRENT_USER, kGuardKey);
    else if (RegCreateKeyExW(HKEY_CURRENT_USER, kGuardKey, 0, nullptr, REG_OPTION_VOLATILE, KEY_WRITE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(key, L"explorer", 0, REG_BINARY, (const BYTE*)r, sizeof *r);
        RegCloseKey(key);
    }
}

static bool ReadRecord(Record* r)
{
    DWORD size = sizeof *r;
    return RegGetValueW(HKEY_CURRENT_USER, kGuardKey, L"explorer", RRF_RT_REG_BINARY, nullptr, r, &size) == ERROR_SUCCESS && size == sizeof *r;
}

static void TurnOff()
{
    wchar_t path[MAX_PATH];
    IniDoc d;
    IniInit(&d);
    if (BarSettingsFile(path, MAX_PATH) && IniLoadFile(&d, path) == INI_OK && IniSetBool(&d, L"general", L"enabled", false)) IniSaveFile(&d, path);
    IniFree(&d);
    WriteRecord(nullptr);
    LOG(L"explorer crashed within 15 seconds of an apply: LiteBar is off");
    for (int i = 0; i < 60 && !FindWindowW(TRAY_CLASS, nullptr); i++) Sleep(500);   // the message needs a taskbar to come from
    Sleep(2000);
    Notify(L"Explorer closed right after LiteBar changed the taskbar, so LiteBar is off. You can turn it on again in the LiteShell Hub.");
}

// Waits until explorer has lived 15 seconds since the last apply. One process does this for all that ran meanwhile.
static int Guard(HANDLE explorer)
{
    const HANDLE one = CreateMutexW(nullptr, FALSE, L"Local\\" TAP_NAME(L"Guard"));
    const HANDLE again = CreateEventW(nullptr, FALSE, FALSE, L"Local\\" TAP_NAME(L"GuardAgain"));
    const HANDLE wait[] = { explorer, again };
    for (;;) {
        const DWORD got = WaitForSingleObject(one, 0);
        if (got != WAIT_OBJECT_0 && got != WAIT_ABANDONED) {
            SetEvent(again);
            return 0;
        }
        DWORD r;
        while ((r = WaitForMultipleObjects(2, wait, FALSE, 15000)) == WAIT_OBJECT_0 + 1) {}
        DWORD code = 0;
        // A crash ends with an NTSTATUS error. A restart from the Hub, Start or Task Manager ends with 0 or 1, PowerShell's with -1.
        if (r == WAIT_OBJECT_0 && GetExitCodeProcess(explorer, &code) && code >= 0x80000000 && code != 0xFFFFFFFF) {
            LOG(L"explorer ended with 0x%08X", code);
            TurnOff();
            ReleaseMutex(one);
            return 4;
        }
        Record last;
        const Record mine = RecordOf(explorer);
        if (ReadRecord(&last) && SameRecord(last, mine)) WriteRecord(nullptr);
        ReleaseMutex(one);
        if (WaitForSingleObject(again, 0) != WAIT_OBJECT_0) return 0;   // an apply came in just now: go on for it
    }
}

// True when an earlier apply was never confirmed and its explorer is gone: the guard was lost with it.
static bool CrashedBefore()
{
    Record r;
    if (!ReadRecord(&r)) return false;
    const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, r.pid);
    const bool alive = p && WaitForSingleObject(p, 0) == WAIT_TIMEOUT && SameRecord(r, RecordOf(p));
    if (p) CloseHandle(p);
    if (alive) return false;
    // A guard that still runs decides itself, from the exit code.
    const HANDLE one = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\" TAP_NAME(L"Guard"));
    if (one) CloseHandle(one);
    return !one;
}

// ---- the DLL in explorer

// When the DLL was built, from its header in the memory of any process.
static DWORD BuildMark(HANDLE process, const BYTE* module)
{
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS nt;
    SIZE_T n;
    if (!ReadProcessMemory(process, module, &dos, sizeof dos, &n) || dos.e_magic != IMAGE_DOS_SIGNATURE) return 0;
    if (!ReadProcessMemory(process, module + dos.e_lfanew, &nt, sizeof nt, &n) || nt.Signature != IMAGE_NT_SIGNATURE) return 0;
    return nt.FileHeader.TimeDateStamp;
}

struct Loaded {
    bool ours, other;   // this build, and any other build (NeonBar's DLL has the same file name)
};

static Loaded FindDll(HANDLE explorer, DWORD mark)
{
    Loaded found = {};
    HANDLE snap;
    while ((snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetProcessId(explorer))) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_BAD_LENGTH) {}
    if (snap == INVALID_HANDLE_VALUE) return { false, true };   // cannot tell: never risk a second copy
    MODULEENTRY32W m = { sizeof m };
    for (BOOL more = Module32FirstW(snap, &m); more; more = Module32NextW(snap, &m))
        if (!lstrcmpiW(m.szModule, kDll)) (BuildMark(explorer, m.modBaseAddr) == mark ? found.ours : found.other) = true;
    CloseHandle(snap);
    return found;
}

static HWND TapWindow() { return FindWindowW(TAP_WINDOW_CLASS, nullptr); }

// Asks the DLL to put everything back and leave. True once explorer let go of it.
static bool Unload(HANDLE explorer, DWORD mark)
{
    if (const HWND w = TapWindow()) PostMessageW(w, TAP_UNLOAD, 0, 0);
    for (int i = 0; i < 100; i++) {   // most often two rounds
        const Loaded now = FindDll(explorer, mark);
        if (!now.ours && !now.other) return true;
        if (!TapWindow() && i > 20) return false;   // no window and still there: it is not going to leave
        if (WaitForSingleObject(explorer, 50) == WAIT_OBJECT_0) return true;
    }
    return false;
}

// The DLL has to attach from inside explorer, on the taskbar's thread: a hook loads it there and a message starts it.
static bool Inject(HMODULE dll, HWND tray, TapMode mode)
{
    const auto proc = (HOOKPROC)GetProcAddress(dll, "TapHookProc");
    const HHOOK hook = proc ? SetWindowsHookExW(WH_CALLWNDPROC, proc, dll, GetWindowThreadProcessId(tray, nullptr)) : nullptr;
    if (!hook) {
        LOG(L"could not hook the taskbar (error %lu)", GetLastError());
        return false;
    }
    DWORD_PTR r;
    SendMessageTimeoutW(tray, WM_NULL, TAP_PING, mode, SMTO_ABORTIFHUNG | SMTO_BLOCK, 5000, &r);
    UnhookWindowsHookEx(hook);
    return TapWindow() != nullptr;
}

// At sign-in the taskbar may not be there yet, or not have its XAML yet.
static HWND WaitForTaskbar()
{
    HWND tray = nullptr;
    for (int i = 0; i < 240; i++) {
        tray = FindWindowW(TRAY_CLASS, nullptr);
        if (tray && FindWindowExW(tray, nullptr, L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr)) return tray;
        Sleep(250);
    }
    return tray;
}

static int Look(HMODULE dll, DWORD mark, HWND tray, HANDLE explorer)
{
    const HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, TAP_READY_EVENT);
    if (!ready) return 3;
    ResetEvent(ready);   // it may be set from an earlier run, whose guard keeps it alive
    if (const HWND w = TapWindow()) {
        PostMessageW(w, TAP_APPLY, 0, 0);
        const bool done = WaitForSingleObject(ready, 5000) == WAIT_OBJECT_0;
        LOG(done ? L"applied again" : L"no answer from explorer");
        return done ? 0 : 3;
    }
    for (int tries = 0; tries < 3; tries++) {
        ResetEvent(ready);
        if (Inject(dll, tray, TAP_MODE_LOOK))
            for (int i = 0; i < 50 && TapWindow(); i++)   // it leaves by itself when it cannot attach
                if (WaitForSingleObject(ready, 100) == WAIT_OBJECT_0) {
                    LOG(L"applied");
                    return 0;
                }
        if (GetPropW(tray, LITEBAR_STATE_PROPERTY)) return 0;   // some of the taskbars are done; the DLL hears about the rest
        LOG(L"try %d: the DLL did not find the taskbar", tries + 1);
        if (!Unload(explorer, mark)) {
            LOG(L"the DLL cannot leave: the look starts after explorer restarts");
            SetPropW(tray, LITEBAR_STATE_PROPERTY, (HANDLE)(INT_PTR)LITEBAR_STATE_NEEDS_RESTART);
            return 2;
        }
        if (WaitForSingleObject(explorer, 0) == WAIT_OBJECT_0) break;
    }
    return 3;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR args, int)
{
    const bool off = wcsstr(args, L"--off") != nullptr, probe = wcsstr(args, L"--probe") != nullptr;
    const HANDLE one = CreateMutexW(nullptr, FALSE, L"Local\\" TAP_NAME(L"Run"));
    WaitForSingleObject(one, 90000);

    wchar_t path[MAX_PATH + 32];
    if (GetTempPathW(MAX_PATH, path)) DeleteFileW(lstrcatW(path, probe ? PROBE_FILE : LOG_FILE));
    if (CrashedBefore()) {
        TurnOff();
        return 4;
    }
    const BarSettings s = BarSettingsLoad();
    const bool wanted = probe || (!off && s.enabled && !s.WindowsLook());
    const HWND tray = wanted ? WaitForTaskbar() : FindWindowW(TRAY_CLASS, nullptr);
    DWORD pid = 0;
    GetWindowThreadProcessId(tray, &pid);
    const HANDLE explorer = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE, FALSE, pid);
    if (!explorer) {
        LOG(L"no taskbar (error %lu)", GetLastError());
        return wanted ? 3 : 0;
    }

    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    while (n && path[n - 1] != L'\\') n--;
    lstrcpyW(path + n, kDll);
    const HMODULE dll = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) LOG(L"could not load %s (error %lu)", path, GetLastError());
    const DWORD mark = dll ? BuildMark(GetCurrentProcess(), (const BYTE*)dll) : 0;

    // Another build is never mixed with this one: Windows would jump to this build's hook address in the other's code.
    const Loaded there = FindDll(explorer, mark);
    const bool clash = there.other || (there.ours && !TapWindow());
    if (!wanted || clash || probe) {
        const bool gone = Unload(explorer, mark);
        if (!wanted) {
            LOG(gone ? L"Windows' look is back" : L"an older DLL stays in explorer until it restarts");
            RemovePropW(tray, LITEBAR_STATE_PROPERTY);
            return gone ? 0 : 2;
        }
        if (!gone && (probe || FindDll(explorer, mark).other)) {
            LOG(L"an older DLL is in explorer: the new one starts after explorer restarts");
            SetPropW(tray, LITEBAR_STATE_PROPERTY, (HANDLE)(INT_PTR)LITEBAR_STATE_NEEDS_RESTART);
            return 2;
        }
    }
    if (!dll) return 3;

    const Record r = RecordOf(explorer);
    WriteRecord(&r);
    int result;
    if (probe) {
        result = Inject(dll, tray, TAP_MODE_PROBE) ? 0 : 3;
        while (TapWindow() && WaitForSingleObject(explorer, 250) == WAIT_TIMEOUT) {}   // about 12 seconds
    } else {
        result = Look(dll, mark, tray, explorer);
        if (result == 3 && WaitForSingleObject(explorer, 0) == WAIT_TIMEOUT)
            Notify(L"LiteBar could not change the taskbar. Another taskbar tool, such as Windhawk or TranslucentTB, may be in the way.");
    }
    ReleaseMutex(one);
    const int guard = Guard(explorer);
    return guard ? guard : result;
}
