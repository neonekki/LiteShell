// LiteShellSetupHelper.exe: the steps of a LiteShell install or uninstall that Inno Setup cannot do itself.
// LiteShell.iss runs it from {tmp} (install) or a copy in {tmp} (uninstall); it shows no UI.
//
//   helper stop <dir> [keep-taskbar]  close Lited, LiteStart and the Hub, take LiteHook.dll and (unless told to keep
//                                     it) TaskbarLiteTap.dll out of explorer, end what else of ours runs from <dir>.
//                                     Exit 10: Lited was running, 0: it was not.
//   helper remove-neontools           uninstall NeonTools, LiteShell's name until 0.11.1. Exit 0: gone, 3010: gone,
//                                     but its taskbar DLL stays in explorer until a restart, 1: it is still there.
//   helper run-as-user <exe> [args]   start exe as the signed-in user through explorer, never elevated.
//   helper open-hub <dir>             open the Hub through Lited, so it joins Lited's group in Task Manager.
//   helper stock-on <dir>             LiteStart -stock on: lift LiteStart's block of the stock Start host.
//   helper restart-needed             note it in HKLM\Software\LiteShell\RebootRequired until Windows restarts.
// Log: %TEMP%\LiteShellSetup.log
#include <windows.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <wrl/client.h>
#include <stdio.h>
#include <string>
#include <vector>

#include "../apps/litesnip/src/common/protocol.h"

using Microsoft::WRL::ComPtr;

static void Log(const wchar_t* fmt, ...)
{
    wchar_t path[MAX_PATH], line[1024];
    if (!GetTempPathW(MAX_PATH, path) || wcscat_s(path, L"LiteShellSetup.log")) return;
    va_list a;
    va_start(a, fmt);
    vswprintf_s(line, fmt, a);
    va_end(a);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"a, ccs=UTF-8") || !f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fwprintf(f, L"%02u:%02u:%02u %ls\n", t.wHour, t.wMinute, t.wSecond, line);
    fclose(f);
}

// False when exe could not be started.
static bool RunAndWait(const std::wstring& exe, const std::wstring& args)
{
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si{ sizeof si };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    WaitForSingleObject(pi.hProcess, 15000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// ---- stopping what runs from the install folder ----

// Every program of the suite is LiteShell.exe, in dir or in its own folder there. dir may hold other people's programs too.
static bool IsOurs(const std::wstring& path, const std::wstring& dir)
{
    for (const wchar_t* folder : { L"", L"\\LiteStart", L"\\LiteBar", L"\\LiteSnip", L"\\Hub" })
        if (!_wcsicmp(path.c_str(), (dir + folder + L"\\LiteShell.exe").c_str())) return true;
    return false;
}

// Whether explorer has a DLL loaded whose name starts with `name`.
static bool InExplorer(const wchar_t* name)
{
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD pid = 0;
    if (!tray || !GetWindowThreadProcessId(tray, &pid)) return false;
    HANDLE snap;
    do snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
    while (snap == INVALID_HANDLE_VALUE && GetLastError() == ERROR_BAD_LENGTH);   // explorer was loading or unloading one
    if (snap == INVALID_HANDLE_VALUE) return false;
    bool loaded = false;
    MODULEENTRY32W me{ sizeof me };
    for (BOOL more = Module32FirstW(snap, &me); more && !loaded; more = Module32NextW(snap, &me))
        loaded = !_wcsnicmp(me.szModule, name, wcslen(name));
    CloseHandle(snap);
    return loaded;
}

// The DLLs leave explorer when asked; waits for it, so their files are free.
static void WaitUntilFree(const wchar_t* name)
{
    for (ULONGLONG end = GetTickCount64() + 5000; GetTickCount64() < end; Sleep(100))
        if (!InExplorer(name)) return Log(L"explorer has no %ls loaded", name);
    Log(L"explorer still has %ls after 5 s", name);
}

// Closes Lited, LiteStart and the Hub, then ends what else of ours still runs from dir.
// Returns true when Lited was running, so it can be started again after an update.
static bool StopAll(const std::wstring& dir, bool keepTaskbar)
{
    bool lited = false;
    if (HWND s = FindWindowW(LITESNIP_DAEMON_WINDOW_CLASS, nullptr)) {
        lited = true;
        DWORD_PTR r;
        SendMessageTimeoutW(s, RegisterWindowMessageW(LITESNIP_COMMAND_MESSAGE), LITESNIP_CMD_QUIT, 0, SMTO_ABORTIFHUNG, 3000, &r);
    }
    if (HWND m = FindWindowW(L"LiteStart.Menu", nullptr)) PostMessageW(m, WM_CLOSE, 0, 0);
    if (HWND h = FindWindowW(L"WinUIDesktopWin32WindowClass", L"LiteShell Hub")) PostMessageW(h, WM_CLOSE, 0, 0);
    if (HWND shell = GetShellWindow()) PostMessageW(shell, RegisterWindowMessageW(L"LiteStart.Unhook"), 0, 0);
    WaitUntilFree(L"LiteHook");
    if (!keepTaskbar && InExplorer(L"TaskbarLiteTap") && RunAndWait(dir + L"\\LiteBar\\LiteShell.exe", L"--off"))
        WaitUntilFree(L"TaskbarLiteTap");

    std::vector<HANDLE> running;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe{ sizeof pe };
    for (BOOL more = Process32FirstW(snap, &pe); more; more = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == GetCurrentProcessId()) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
        wchar_t path[MAX_PATH];
        DWORD n = MAX_PATH;
        if (p && QueryFullProcessImageNameW(p, 0, path, &n) && IsOurs(path, dir)) running.push_back(p);
        else if (p) CloseHandle(p);
    }
    CloseHandle(snap);
    if (!running.empty() && WaitForMultipleObjects((DWORD)running.size(), running.data(), TRUE, 5000) != WAIT_OBJECT_0)
        for (HANDLE p : running)
            if (WaitForSingleObject(p, 0) == WAIT_TIMEOUT) TerminateProcess(p, 1), WaitForSingleObject(p, 2000);
    for (HANDLE p : running) CloseHandle(p);
    Log(L"stopped: Lited %ls, %zu processes from %ls", lited ? L"was running" : L"was not running", running.size(), dir.c_str());
    return lited;
}

// ---- coming from NeonTools ----

static const wchar_t kNeonTools[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{132071C2-3540-4ED4-B884-6FC06DDB581A}_is1";

// Runs the uninstaller that `key` names and waits for it. True when it is gone, and when there was none.
static bool Uninstall(HKEY root, const wchar_t* key, DWORD timeout)
{
    wchar_t cmd[MAX_PATH + 100];
    auto registered = [&] {
        DWORD size = MAX_PATH * sizeof(wchar_t);
        return RegGetValueW(root, key, L"UninstallString", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, cmd, &size) == ERROR_SUCCESS;
    };
    if (!registered()) return true;
    const ULONGLONG end = GetTickCount64() + timeout;
    wcscat_s(cmd, L" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART");
    STARTUPINFOW si{ sizeof si };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return Log(L"%ls: error %lu", cmd, GetLastError()), false;
    // The key goes first and the files after it. The uninstaller ends when both are done.
    DWORD code = STILL_ACTIVE;
    WaitForSingleObject(pi.hProcess, timeout);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    while (!code && registered() && GetTickCount64() < end) Sleep(100);
    Log(L"uninstaller: exit %lu", code);
    return !code && !registered();
}

// ---- starting programs as the user ----

// Starts exe as the signed-in user: explorer's own ShellExecute, so it does not inherit admin rights.
static bool RunAsUser(const std::wstring& exe, const std::wstring& args)
{
    ComPtr<IShellWindows> windows;
    ComPtr<IDispatch> disp, background, app;
    ComPtr<IServiceProvider> sp;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IShellFolderViewDual> folderView;
    ComPtr<IShellDispatch2> shell;
    VARIANT empty{};
    long hwnd = 0;
    HRESULT hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows));
    if (SUCCEEDED(hr)) hr = windows->FindWindowSW(&empty, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &disp);
    if (hr == S_OK) hr = disp.As(&sp);
    if (SUCCEEDED(hr)) hr = sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser));
    if (SUCCEEDED(hr)) hr = browser->QueryActiveShellView(&view);
    if (SUCCEEDED(hr)) hr = view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background));
    if (SUCCEEDED(hr)) hr = background.As(&folderView);
    if (SUCCEEDED(hr)) hr = folderView->get_Application(&app);
    if (SUCCEEDED(hr)) hr = app.As(&shell);
    if (SUCCEEDED(hr)) {
        VARIANT vArgs{}, vDir{}, vOp{}, vShow{};
        vArgs.vt = vDir.vt = vOp.vt = VT_BSTR;
        vArgs.bstrVal = SysAllocString(args.c_str());
        vDir.bstrVal = SysAllocString(exe.substr(0, exe.rfind(L'\\')).c_str());
        vOp.bstrVal = SysAllocString(L"open");
        vShow.vt = VT_I4;
        vShow.lVal = SW_SHOWNORMAL;
        BSTR file = SysAllocString(exe.c_str());
        hr = shell->ShellExecute(file, vArgs, vDir, vOp, vShow);
        SysFreeString(file);
        VariantClear(&vArgs), VariantClear(&vDir), VariantClear(&vOp);
    }
    Log(L"start as user %ls %ls: 0x%08X", exe.c_str(), args.c_str(), (unsigned)hr);
    return SUCCEEDED(hr);
}

static bool OpenHub(const std::wstring& dir)
{
    HWND lited;
    for (int i = 0; !(lited = FindWindowW(LITESNIP_DAEMON_WINDOW_CLASS, nullptr)) && i < 50; i++) Sleep(100);   // setup may have just started it
    AllowSetForegroundWindow(ASFW_ANY);
    DWORD_PTR opened = 0;
    if (lited) SendMessageTimeoutW(lited, RegisterWindowMessageW(LITESNIP_COMMAND_MESSAGE), LITED_CMD_OPEN_HUB, LITE_PAGE_HOME, SMTO_ABORTIFHUNG, 3000, &opened);
    return opened || RunAsUser(dir + L"\\Hub\\LiteShell.exe", L"");
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 3;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc < 2) return 2;
    const std::wstring verb = argv[1], arg = argc > 2 ? argv[2] : L"";
    Log(L"helper %ls %ls", verb.c_str(), arg.c_str());
    int r = 2;
    if (verb == L"stop") {
        r = StopAll(arg, argc > 3 && !wcscmp(argv[3], L"keep-taskbar")) ? 10 : 0;
    } else if (verb == L"remove-neontools") {
        r = !Uninstall(HKEY_LOCAL_MACHINE, kNeonTools, 60000) ? 1 : InExplorer(L"TaskbarLiteTap") ? 3010 : 0;
    } else if (verb == L"run-as-user") {
        std::wstring args;
        for (int i = 3; i < argc; i++) args += (i > 3 ? L" " : L"") + std::wstring(argv[i]);
        r = RunAsUser(arg, args) ? 0 : 1;
    } else if (verb == L"open-hub") {
        r = OpenHub(arg) ? 0 : 1;
    } else if (verb == L"stock-on") {
        RunAndWait(arg + L"\\LiteStart\\LiteShell.exe", L"-stock on");
        r = 0;
    } else if (verb == L"restart-needed") {   // volatile: Windows drops the key when it restarts
        HKEY k;
        r = RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"Software\\LiteShell\\RebootRequired", 0, nullptr, REG_OPTION_VOLATILE, KEY_WRITE, nullptr, &k, nullptr);
        if (!r) RegCloseKey(k);
    }
    LocalFree(argv);
    Log(L"helper %ls: exit %d", verb.c_str(), r);
    return r;
}
