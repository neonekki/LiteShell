// What TaskbarLite.exe and TaskbarLiteTap.dll agree on.
#pragma once
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include "protocol.h"   // LITEBAR_STATE_PROPERTY

// The test build styles tests/bar_host.cpp's windows instead of the taskbar.
#ifdef LITEBAR_TEST
#define TRAY_CLASS L"LiteBarTest.Tray"
#define SECONDARY_TRAY_CLASS L"LiteBarTest.SecondaryTray"
#define TAP_NAME(x) L"LiteBarTest." x
#else
#define TRAY_CLASS L"Shell_TrayWnd"
#define SECONDARY_TRAY_CLASS L"Shell_SecondaryTrayWnd"
#define TAP_NAME(x) L"LiteBar." x
#endif

// The DLL's hidden window on the taskbar's thread. These numbers never change: a newer exe has to be able to unload an
// older DLL. Post them; the DLL sets TAP_READY_EVENT once the look is on.
#define TAP_WINDOW_CLASS TAP_NAME(L"Tap")
#define TAP_READY_EVENT L"Local\\" TAP_NAME(L"Ready")
enum TapMessage {
    TAP_APPLY = WM_APP + 1,    // read the settings again and apply them
    TAP_UNLOAD = WM_APP + 2,   // put Windows' look back and leave explorer
};

// The exe hooks the taskbar's thread and sends WM_NULL with this wParam to start the DLL there. lParam: TapMode.
constexpr WPARAM TAP_PING = 0x4C425031;
enum TapMode { TAP_MODE_LOOK, TAP_MODE_PROBE };

#define LOG_FILE TAP_NAME(L"log")
#define PROBE_FILE TAP_NAME(L"probe.log")

// One line in a file in %TEMP%. The exe starts LOG_FILE again on each run.
inline void LogLine(const wchar_t* file, const wchar_t* fmt, ...)
{
    wchar_t path[MAX_PATH + 32], line[600];
    va_list a;
    va_start(a, fmt);
    _vsnwprintf_s(line, _TRUNCATE, fmt, a);
    va_end(a);
    const DWORD n = GetTempPathW(MAX_PATH, path);
    if (!n || n > MAX_PATH) return;
    wcscat_s(path, file);
    HANDLE f = CreateFileW(path, GENERIC_READ | FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz{};
    if (GetFileSizeEx(f, &sz) && sz.QuadPart > 256 * 1024) {
        CloseHandle(f);
        f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
    }
    char out[1300];
    const int len = WideCharToMultiByte(CP_UTF8, 0, line, -1, out, sizeof out - 2, nullptr, nullptr);
    if (len > 0) {
        out[len - 1] = '\r', out[len] = '\n';
        DWORD w;
        WriteFile(f, out, len + 1, &w, nullptr);
    }
    CloseHandle(f);
}