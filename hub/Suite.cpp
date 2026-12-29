#include "pch.h"
#include "Suite.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <dwmapi.h>
#include <shlobj.h>

using namespace winrt;
namespace json = Windows::Data::Json;

const HubApp kSuite = { L"liteshell", IDR_SCHEMA_LITESHELL, L"LiteShell.exe", 0, 0, 0, LITE_PAGE_APPEARANCE, L"E771" };
const HubApp kStart = { L"litestart", IDR_SCHEMA_LITESTART, L"LiteStart\\LiteShell.exe", LITED_CMD_START_ON, LITED_CMD_START_OFF,
                        LITED_STATUS_START_ENABLED, LITE_PAGE_START, L"ECA5" };
const HubApp kTaskbar = { L"litebar", IDR_SCHEMA_LITEBAR, L"LiteBar\\LiteShell.exe", LITED_CMD_TASKBAR_ON, LITED_CMD_TASKBAR_OFF,
                          LITED_STATUS_TASKBAR_ENABLED, LITE_PAGE_TASKBAR, L"E90E" };
const HubApp kScreenshots = { L"litesnip", IDR_SCHEMA_LITESNIP, L"LiteSnip\\LiteShell.exe", LITESNIP_CMD_ENABLE, LITESNIP_CMD_DISABLE,
                              LITESNIP_STATUS_ENABLED, LITE_PAGE_SCREENSHOTS, L"E722" };

HubApp const* AppByPage(int page)
{
    for (auto const* app : kApps)
        if (app->page == page) return app;
    return nullptr;
}

// The Hub sits in <install>\Hub with its Windows App SDK files; the apps sit in <install>.
std::wstring InstallDir()
{
    static const std::wstring dir = [] {
        wchar_t p[MAX_PATH];
        GetModuleFileNameW(nullptr, p, MAX_PATH);
        *wcsrchr(p, L'\\') = 0;
        *wcsrchr(p, L'\\') = 0;
        return std::wstring(p);
    }();
    return dir;
}

std::wstring ExpandPath(std::wstring const& path)
{
    std::wstring in = path;
    static constexpr std::wstring_view kPictures = L"%PICTURES%";
    if (_wcsnicmp(in.c_str(), kPictures.data(), kPictures.size()) == 0) {
        PWSTR pictures = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &pictures))) in = pictures + in.substr(kPictures.size());
        CoTaskMemFree(pictures);
    }
    wchar_t out[2048];
    const DWORD n = ExpandEnvironmentStringsW(in.c_str(), out, _countof(out));
    return n && n <= _countof(out) ? out : in;
}

std::wstring LogFile()
{
    wchar_t path[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, path);
    return std::wstring(path) + L"LiteShellHub.log";
}

void Log(std::wstring const& text)
{
    static std::mutex lock;
    std::lock_guard guard(lock);
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t stamp[32];
    swprintf_s(stamp, L"%04u-%02u-%02u %02u:%02u:%02u.%03u ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    const std::string line = to_string(stamp + text + L"\r\n");
    HANDLE f = CreateFileW(LogFile().c_str(), GENERIC_READ | FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(f, &size) && size.QuadPart > 256 * 1024) {   // start over instead of growing forever
        CloseHandle(f);
        f = CreateFileW(LogFile().c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
    }
    DWORD written = 0;
    WriteFile(f, line.data(), DWORD(line.size()), &written, nullptr);
    CloseHandle(f);
}

// ---- settings

json::JsonObject Schema(HubApp const& app)
{
    static std::map<int, json::JsonObject> parsed;   // UI thread only
    if (auto it = parsed.find(app.schema); it != parsed.end()) return it->second;
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(app.schema), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    const char* data = static_cast<const char*>(LockResource(LoadResource(nullptr, r)));
    return parsed.emplace(app.schema, json::JsonObject::Parse(to_hstring(std::string_view(data, SizeofResource(nullptr, r))))).first->second;
}

json::JsonObject SchemaItem(HubApp const& app, std::wstring const& section, std::wstring const& key)
{
    for (auto const& g : Schema(app).GetNamedArray(L"groups"))
        for (auto const& i : g.GetObject().GetNamedArray(L"items"))
            if (i.GetObject().GetNamedString(L"section") == section && i.GetObject().GetNamedString(L"key") == key) return i.GetObject();
    return nullptr;
}

std::wstring SettingsFile(HubApp const& app)
{
    return ExpandPath(Schema(app).GetNamedString(L"file").c_str());
}

bool Installed(HubApp const& app)
{
    static std::map<HubApp const*, bool> cache;
    if (auto it = cache.find(&app); it != cache.end()) return it->second;
    const bool present = GetFileAttributesW((InstallDir() + L"\\" + app.exe).c_str()) != INVALID_FILE_ATTRIBUTES;
    return cache.emplace(&app, present).first->second;
}

// Lited knows best. Without it, the file is read as the apps read it: with no value only LiteSnip is on.
bool AppOn(HubApp const& app, SuiteStatus const& status)
{
    if (!Installed(app)) return false;
    if (status.lited) return (status.lited & app.flag) != 0;
    return Settings(app).Bool(L"general", L"enabled", &app == &kScreenshots);
}

struct Change {
    HubApp const* app;
    std::wstring section, key, value;
    std::function<void()> failed;
    bool At(HubApp const& a, std::wstring const& s, std::wstring const& k) const { return app == &a && section == s && key == k; }
};
using Batch = std::vector<Change>;

// UI thread only. Caches each app's parsed INI so clicks, drags and previews never re-read disk;
// invalidated on window activation so external edits are picked up.
struct CachedIni {
    IniDoc doc{};
    bool loaded = false;
    bool readable = true;
    ~CachedIni() { if (loaded) IniFree(&doc); }
};
static std::map<HubApp const*, CachedIni> g_iniCache;

static CachedIni& CacheFor(HubApp const& app)
{
    CachedIni& c = g_iniCache[&app];
    if (!c.loaded) {
        IniInit(&c.doc);
        const IniLoadResult r = IniLoadFile(&c.doc, SettingsFile(app).c_str());
        c.readable = r == INI_OK || r == INI_MISSING;
        c.loaded = true;
    }
    return c;
}

void InvalidateSettings(HubApp const* app)
{
    if (!app) {
        for (auto& [k, c] : g_iniCache) {
            if (c.loaded) IniFree(&c.doc);
            c.loaded = false;
        }
        return;
    }
    if (auto it = g_iniCache.find(app); it != g_iniCache.end() && it->second.loaded) {
        IniFree(&it->second.doc);
        it->second.loaded = false;
    }
}

// Both on the UI thread only. A batch stays in g_writing until its file is written, so a page opened meanwhile shows the new values.
static Batch g_waiting;
static std::vector<std::shared_ptr<Batch>> g_writing;
static Microsoft::UI::Dispatching::DispatcherQueueTimer g_saveTimer{ nullptr };

Settings::Settings(HubApp const& app) : m_app(app)
{
    CachedIni& c = CacheFor(app);
    readable = c.readable;
    m_doc = &c.doc;
}

std::wstring Settings::Get(std::wstring const& section, std::wstring const& key, std::wstring const& fallback) const
{
    for (auto const& c : g_waiting)
        if (c.At(m_app, section, key)) return c.value;
    for (auto b = g_writing.rbegin(); b != g_writing.rend(); ++b)
        for (auto const& c : **b)
            if (c.At(m_app, section, key)) return c.value;
    wchar_t v[2048];   // LiteStart reads its [search] lists up to 2047; a shorter buffer cut them and saved them cut
    return IniGet(m_doc, section.c_str(), key.c_str(), v, _countof(v)) ? v : fallback;
}

std::wstring Settings::Get(json::JsonObject const& item) const
{
    return Get(item.GetNamedString(L"section").c_str(), item.GetNamedString(L"key").c_str(), item.GetNamedString(L"default").c_str());
}

bool Settings::Bool(std::wstring const& section, std::wstring const& key, bool fallback) const
{
    return IsTrue(Get(section, key, L""), fallback);
}

bool IsTrue(std::wstring const& value, bool fallback)
{
    for (auto word : fallback ? std::initializer_list<const wchar_t*>{ L"false", L"0", L"no", L"off" } : std::initializer_list<const wchar_t*>{ L"true", L"1", L"yes", L"on" })
        if (!_wcsicmp(value.c_str(), word)) return !fallback;
    return fallback;
}

// On the worker. True when every change of this app is in its file.
static bool WriteFile(HubApp const& app, std::wstring const& file, Batch const& batch)
{
    IniDoc doc;
    IniInit(&doc);
    const IniLoadResult r = IniLoadFile(&doc, file.c_str());
    bool ok = r == INI_OK || r == INI_MISSING;
    bool appearance = false, hotkey = false;
    for (auto const& c : batch) {
        if (c.app != &app) continue;
        ok = ok && IniSet(&doc, c.section.c_str(), c.key.c_str(), c.value.c_str());
        appearance |= c.section == L"appearance";
        hotkey |= c.section == L"hotkey" || c.section == L"general";
    }
    if (ok) {
        CreateDirectoryW(file.substr(0, file.rfind(L'\\')).c_str(), nullptr);
        ok = IniSaveFile(&doc, file.c_str());
    }
    IniFree(&doc);
    if (!ok) {
        Log(L"could not save " + file);
        return false;
    }
    if (&app == &kSuite && appearance) Lited(LITED_CMD_APPEARANCE);
    if (&app == &kStart) Lited(LITED_CMD_START_RELOAD);
    if (&app == &kTaskbar) Lited(LITED_CMD_TASKBAR_APPLY);
    if (&app == &kScreenshots && hotkey) Lited(LITESNIP_CMD_RELOAD);   // a capture reads the rest itself
    return true;
}

static void Flush()
{
    if (g_waiting.empty()) return;
    auto batch = std::make_shared<Batch>(std::move(g_waiting));
    g_waiting.clear();
    g_writing.push_back(batch);
    std::vector<std::pair<HubApp const*, std::wstring>> files;   // the paths come from the schema, which is the UI thread's
    for (auto const* app : { &kSuite, &kStart, &kTaskbar, &kScreenshots })
        if (std::any_of(batch->begin(), batch->end(), [app](Change const& c) { return c.app == app; })) files.emplace_back(app, SettingsFile(*app));
    OnWorker([batch, files] {
        std::vector<HubApp const*> failed;
        for (auto const& [app, file] : files)
            if (!WriteFile(*app, file, *batch)) failed.push_back(app);
        OnUi([batch, failed] {
            for (auto const& c : *batch) {
                if (std::find(failed.begin(), failed.end(), c.app) != failed.end()) continue;
                if (auto it = g_iniCache.find(c.app); it != g_iniCache.end() && it->second.loaded)
                    IniSet(&it->second.doc, c.section.c_str(), c.key.c_str(), c.value.c_str());
            }
            std::erase(g_writing, batch);
            if (std::any_of(batch->begin(), batch->end(), [](Change const& c) { return c.app == &kSuite; })) SuiteSaved();
            for (auto const& c : *batch)
                if (c.failed && std::find(failed.begin(), failed.end(), c.app) != failed.end()) c.failed();
        });
    });
}

void Save(HubApp const& app, std::wstring const& section, std::wstring const& key, std::wstring const& value, std::function<void()> failed)
{
    std::erase_if(g_waiting, [&](Change const& c) { return c.At(app, section, key); });
    g_waiting.push_back({ &app, section, key, value, std::move(failed) });
    g_saveTimer.Start();   // again from zero: a dragged slider is one write
}

// ---- the worker

static std::mutex g_lock;
static std::condition_variable g_wake;
static std::deque<std::function<void()>> g_jobs;
static std::atomic<bool> g_closing{ false };
static bool g_stop = false;
static std::thread g_worker;
static Microsoft::UI::Dispatching::DispatcherQueue g_ui{ nullptr };

static void WorkerRun()
{
    std::unique_lock lock(g_lock);
    for (;;) {
        g_wake.wait(lock, [] { return g_stop || !g_jobs.empty(); });
        if (g_jobs.empty()) return;
        auto job = std::move(g_jobs.front());
        g_jobs.pop_front();
        lock.unlock();
        job();
        job = nullptr;
        lock.lock();
    }
}

void WorkerStart()
{
    g_ui = Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
    g_saveTimer = g_ui.CreateTimer();
    g_saveTimer.Interval(std::chrono::milliseconds(150));
    g_saveTimer.IsRepeating(false);
    g_saveTimer.Tick([](auto&&, auto&&) { Flush(); });
    g_worker = std::thread(WorkerRun);
}

void WorkerStop()
{
    g_closing.store(true, std::memory_order_release);
    g_saveTimer.Stop();
    Flush();
    {
        std::lock_guard lock(g_lock);
        g_stop = true;
    }
    g_wake.notify_one();
    g_worker.join();
}

void OnWorker(std::function<void()> job)
{
    {
        std::lock_guard lock(g_lock);
        g_jobs.push_back(std::move(job));
    }
    g_wake.notify_one();
}

void OnUi(std::function<void()> job)
{
    g_ui.TryEnqueue([job = std::move(job)] {
        if (!g_stop) job();
    });
}

// ---- Lited

static HWND LitedWindow() { return FindWindowW(LITESNIP_DAEMON_WINDOW_CLASS, nullptr); }

LRESULT Lited(WPARAM command, LPARAM value)
{
    static const UINT message = RegisterWindowMessageW(LITESNIP_COMMAND_MESSAGE);
    HWND h = LitedWindow();
    DWORD_PTR r = 0;
    return h && SendMessageTimeoutW(h, message, command, value, SMTO_ABORTIFHUNG, 3000, &r) ? LRESULT(r) : 0;
}

bool StartLited()
{
    if (LitedWindow()) return true;
    const std::wstring dir = InstallDir(), exe = dir + L"\\LiteShell.exe";
    std::wstring cmd = L"\"" + exe + L"\"";
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) return false;
    WaitForInputIdle(pi.hProcess, 5000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return LitedWindow() != nullptr;
}

// Off the screen at once, so neither the Hub nor its closing animation is in the picture.
void HideForCapture(HWND hub)
{
    DWORD pid = 0;   // Lited passes the right to come to the front on to the capture
    if (HWND h = LitedWindow(); h && GetWindowThreadProcessId(h, &pid)) AllowSetForegroundWindow(pid);
    const BOOL still = TRUE;
    DwmSetWindowAttribute(hub, DWMWA_TRANSITIONS_FORCEDISABLED, &still, sizeof still);
    ShowWindow(hub, SW_HIDE);
}

bool TakeScreenshot(HWND hub)
{
    auto show = [hub] {   // never waits for the window, which may be closing and waiting for the worker
        if (g_closing.load(std::memory_order_acquire) || !IsWindow(hub)) return;
        const BOOL still = FALSE;
        DwmSetWindowAttribute(hub, DWMWA_TRANSITIONS_FORCEDISABLED, &still, sizeof still);
        ShowWindowAsync(hub, SW_SHOW);
    };
    DwmFlush();
    if (!StartLited() || !Lited(LITESNIP_CMD_CAPTURE)) {
        show();
        return false;
    }
    // Its own thread: a capture lasts as long as the user wants, and closing the Hub waits for the worker.
    std::thread([show] {
        HANDLE capture = nullptr;   // the capture's mutex, there moments after the command
        for (int i = 0; i < 30 && !(capture = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, LITESNIP_CAPTURE_MUTEX)); ++i) Sleep(100);
        if (capture) {
            WaitForSingleObject(capture, INFINITE);
            ReleaseMutex(capture);
            CloseHandle(capture);
        }
        show();
    }).detach();
    return true;
}

int ReadBarState()
{
    if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr))
        return int(reinterpret_cast<INT_PTR>(GetPropW(tray, LITEBAR_STATE_PROPERTY)));
    return 0;
}

SuiteStatus ReadStatus(HWND watcher)
{
    SuiteStatus s;
    Lited(LITED_CMD_WATCH, reinterpret_cast<LPARAM>(watcher));
    s.lited = Lited(LITESNIP_CMD_GET_STATUS);
    s.bar = ReadBarState();
    return s;
}
