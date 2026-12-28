#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"
#include "appid.h"
#include <restrictederrorinfo.h>
#include <roerrorapi.h>

#if __has_include("App.xaml.g.cpp")
#include "App.xaml.g.cpp"
#endif
#if __has_include("App.xaml.g.hpp")
#include "App.xaml.g.hpp"
#endif

using namespace winrt;
using namespace Microsoft::UI::Xaml;

int g_startPage = -1;   // LiteHubPage from --page, or -1 for the page of last time

// Names the module and offset of a native crash, which XAML's UnhandledException never sees.
static LONG WINAPI LogCrash(EXCEPTION_POINTERS* p)
{
    const void* at = p->ExceptionRecord->ExceptionAddress;
    HMODULE module = nullptr;
    wchar_t name[MAX_PATH] = L"?", text[400];
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(at), &module))
        GetModuleFileNameW(module, name, MAX_PATH);
    swprintf_s(text, L"crash code=0x%08lX in %s +0x%zX", p->ExceptionRecord->ExceptionCode, name,
               size_t(static_cast<const char*>(at) - reinterpret_cast<const char*>(module)));
    Log(text);
    return EXCEPTION_CONTINUE_SEARCH;
}

// --page takes a LiteHubPage as its number or its name.
static int PageFrom(const wchar_t* text)
{
    static const wchar_t* const kNames[] = { L"home", L"appearance", L"start", L"taskbar", L"screenshots", L"system" };
    for (int i = 0; i < int(std::size(kNames)); ++i)
        if (!_wcsicmp(text, kNames[i]) || (text[0] == L'0' + i && !text[1])) return i;
    return -1;
}

// The window of the Hub that already runs, with the page to show. It may still be starting.
static void HandOver()
{
    HWND w = nullptr;
    for (int i = 0; i < 20 && !(w = FindWindowW(L"WinUIDesktopWin32WindowClass", L"LiteShell Hub")); ++i) Sleep(100);
    if (!w) return;
    if (g_startPage >= 0) PostMessageW(w, RegisterWindowMessageW(LITE_HUB_PAGE_MESSAGE), WPARAM(g_startPage), 0);
    if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
    SetForegroundWindow(w);
}

// The generated entry point would load all of XAML before a second start notices the first.
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    LiteSetAppId();   // one Task Manager group with the other LiteShell processes
    SetUnhandledExceptionFilter(LogCrash);
    int argc = 0;
    if (wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i + 1 < argc; ++i)
            if (!_wcsicmp(argv[i], L"--page")) g_startPage = PageFrom(argv[i + 1]);
        LocalFree(argv);
    }
    CreateMutexW(nullptr, FALSE, L"Local\\LiteShellHub");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HandOver();
        return 0;
    }
    init_apartment(apartment_type::single_threaded);
    Application::Start([](auto&&) { make<LiteShellHub::implementation::App>(); });
    return 0;
}

namespace winrt::LiteShellHub::implementation
{
    App::App()
    {
        // An error in an event handler is logged and the Hub stays open.
        UnhandledException([](IInspectable const&, UnhandledExceptionEventArgs const& e) {
            wchar_t text[600];
            swprintf_s(text, L"unhandled hr=0x%08X %.500s", unsigned(e.Exception().value), e.Message().c_str());
            Log(text);
            com_ptr<IRestrictedErrorInfo> info; GetRestrictedErrorInfo(info.put());
            Log(info ? L"TEMP info" : L"TEMP no info");
            if (info) { BSTR a{}, b{}, c{}; HRESULT h{}; info->GetErrorDetails(&a, &h, &b, &c); swprintf_s(text, L"TEMP %08X %.200s | %.200s | %.100s", unsigned(h), a ? a : L"", b ? b : L"", c ? c : L""); Log(text);
              if (auto s = info.try_as<ILanguageExceptionStackBackTrace>()) { ULONG_PTR f[60]; ULONG n = 0; s->GetStackBackTrace(60, f, &n);
                for (ULONG i = 0; i < n; ++i) { HMODULE m{}; wchar_t name[MAX_PATH] = L"?"; GetModuleHandleExW(6, LPCWSTR(f[i]), &m); GetModuleFileNameW(m, name, MAX_PATH); swprintf_s(text, L"TEMP  %.100s+0x%zX", wcsrchr(name, L'\\') ? wcsrchr(name, L'\\') + 1 : name, size_t(f[i]) - size_t(m)); Log(text); } } else Log(L"TEMP no stack"); }
            { void* f[62]; USHORT n = CaptureStackBackTrace(0, 62, f, nullptr); for (USHORT i = 0; i < n; ++i) { HMODULE m{}; wchar_t name[MAX_PATH] = L"?"; GetModuleHandleExW(6, LPCWSTR(f[i]), &m); GetModuleFileNameW(m, name, MAX_PATH); swprintf_s(text, L"TEMP  here %.100s+0x%zX", wcsrchr(name, L'\\') ? wcsrchr(name, L'\\') + 1 : name, size_t(f[i]) - size_t(m)); Log(text); } }
            e.Handled(true);
        });
    }

    void App::OnLaunched(LaunchActivatedEventArgs const&)
    {
        window = make<MainWindow>();
        window.Activate();
    }
}
