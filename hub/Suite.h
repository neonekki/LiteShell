// What the Hub knows about the suite: its apps, their settings files, Lited, and the one worker thread that
// writes files and sends commands, so the window never waits for either.
#pragma once
#include "resource.h"
#include "ini_values.h"
#include "protocol.h"

struct HubApp {
    const wchar_t* id;
    int schema;           // RCDATA id
    const wchar_t* exe;   // in the install folder
    WPARAM on, off;       // Lited's commands
    LRESULT flag;         // set in Lited's status while the app is on
    int page;             // LiteHubPage
    const wchar_t* glyph; // sidebar & Appearance icon
};
extern const HubApp kSuite, kStart, kTaskbar, kScreenshots;
inline const HubApp* const kApps[] = { &kStart, &kTaskbar, &kScreenshots };
HubApp const* AppByPage(int page);

struct SuiteStatus {
    LRESULT lited = 0;    // GET_STATUS, 0 when Lited does not run
    int bar = 0;          // LiteBarState
};

std::wstring InstallDir();
std::wstring ExpandPath(std::wstring const& path);   // environment variables, and LiteSnip's %PICTURES%
void Log(std::wstring const& text);                  // %TEMP%\LiteShellHub.log
std::wstring LogFile();

winrt::Windows::Data::Json::JsonObject Schema(HubApp const& app);
winrt::Windows::Data::Json::JsonObject SchemaItem(HubApp const& app, std::wstring const& section, std::wstring const& key);
std::wstring SettingsFile(HubApp const& app);
bool Installed(HubApp const& app);
bool AppOn(HubApp const& app, SuiteStatus const& status);
bool IsTrue(std::wstring const& value, bool fallback);   // as IniGetBool reads it

// One app's settings.ini as the Hub sees it: the file, plus the changes that are not written yet.
class Settings
{
public:
    explicit Settings(HubApp const& app);
    ~Settings() = default;
    Settings(Settings const&) = delete;
    std::wstring Get(std::wstring const& section, std::wstring const& key, std::wstring const& fallback) const;
    std::wstring Get(winrt::Windows::Data::Json::JsonObject const& item) const;
    bool Bool(std::wstring const& section, std::wstring const& key, bool fallback) const;
    bool readable;

private:
    HubApp const& m_app;
    IniDoc const* m_doc;
};

void InvalidateSettings(HubApp const* app = nullptr);   // UI thread: forces re-read from disk on next Settings()
int ReadBarState();                                     // reads Explorer's LiteBar state property directly

// Writes a value a moment later, together with other changes made meanwhile, and tells the app through Lited.
// `failed` runs on the UI thread when the file could not be written.
void Save(HubApp const& app, std::wstring const& section, std::wstring const& key, std::wstring const& value,
          std::function<void()> failed = {});

void SuiteSaved();                                 // the window's: the suite's own file changed

void WorkerStart();                                // on the UI thread, before the others
void WorkerStop();                                 // writes what is waiting, then ends the thread
void OnWorker(std::function<void()> job);          // one after another, in order
void HideForCapture(HWND hub);                     // on the UI thread, before TakeScreenshot
void OnUi(std::function<void()> job);              // dropped once the window is closed

// The rest of this file runs on the worker: these wait for another process.
LRESULT Lited(WPARAM command, LPARAM value = 0);   // 0 when Lited does not run or answer
bool StartLited();
bool TakeScreenshot(HWND hub);                      // the Hub comes back when the capture is over. False when none can start
SuiteStatus ReadStatus(HWND watcher);              // also asks Lited to post LITED_CHANGED_MESSAGE to it
