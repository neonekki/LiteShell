// Settings in %APPDATA%\LiteStart\settings.ini (people and the LiteShell Hub write it), pins and the
// most used list in state.json beside it (only LiteStart writes it).
#include "litestart.h"
#include <shlobj.h>
#include <algorithm>
#include <mutex>
#include <thread>
#include <nlohmann/json.hpp>
#include "ini_values.h"

using json = nlohmann::json;

static const wchar_t* const kLayouts[] = {L"classic", L"bar"};
static const wchar_t* const kStyles[] = {L"lite", L"win11"};
static const wchar_t* const kMaterials[] = {L"acrylic", L"mica", L"mica_alt", L"solid"};
static const wchar_t* const kWebs[] = {L"browser", L"google", L"bing", L"duckduckgo", L"brave", L"ecosia"};

static const wchar_t kTemplate[] =
    L"; LiteStart settings\r\n"
    L"; Every key is optional. A missing or invalid value falls back to the default.\r\n"
    L"; Pins and the most used list are in state.json beside this file.\r\n"
    L"; [general] enabled: true|false, LiteStart replaces Windows' Start menu.\r\n"
    L"; [look] layout: classic|bar. style: lite|win11. material: acrylic|mica|mica_alt|solid. compact: true|false.\r\n"
    L"; [menu] most_used, show_recent: true|false.\r\n"
    L"; [search] windows, settings, commands, files, include_folders: true|false.\r\n"
    L"; [search] web_engine: browser|google|bing|duckduckgo|brave|ecosia.\r\n"
    L"; [search] hide: name patterns to leave out, ';' between them (*.log;temp*).\r\n"
    L"; [search] locations: folders to search for files, ';' between them. Empty: Desktop, Documents, Downloads, Pictures, Videos, Music.\r\n"
    L"\r\n[meta]\r\nschema_version=2\r\n";

static std::string Utf8(std::wstring const& s) {
  std::string out(WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr), '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), out.data(), int(out.size()), nullptr, nullptr);
  return out;
}
static std::wstring Wide(std::string const& s) {
  std::wstring out(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), int(out.size()));
  return out;
}

static std::wstring Roaming(wchar_t const* name) {
  PWSTR p = nullptr;
  std::wstring file;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) file = std::wstring(p) + L"\\" + name;
  CoTaskMemFree(p);
  return file;
}

// ---- settings.ini

// Another program holds the file for a moment (the Hub saving, a backup): worth half a second before giving up.
static IniLoadResult LoadIni(IniDoc* d, std::wstring const& file) {
  IniLoadResult r = IniLoadFile(d, file.c_str());
  for (int i = 0; r == INI_READ_ERROR && i < 10; ++i) Sleep(50), r = IniLoadFile(d, file.c_str());
  return r;
}

void ReloadSettings(Settings& s) {
  IniDoc d;
  IniInit(&d);
  if (LoadIni(&d, Roaming(L"LiteStart\\settings.ini")) == INI_READ_ERROR) return LOG(L"settings.ini cannot be read; the settings stay as they are");
  Settings n;
  int layout = int(n.layout), style = int(n.style);
  IniGetBool(&d, L"general", L"enabled", &n.enabled);
  IniGetChoice(&d, L"look", L"layout", kLayouts, 2, &layout);
  n.layout = Layout(layout);
  IniGetChoice(&d, L"look", L"style", kStyles, 2, &style);
  n.style = Style(style);
  IniGetChoice(&d, L"look", L"material", kMaterials, 4, &n.material);
  IniGetBool(&d, L"look", L"compact", &n.compact);
  IniGetBool(&d, L"menu", L"most_used", &n.mostUsed);
  IniGetBool(&d, L"menu", L"show_recent", &n.recent);
  IniGetBool(&d, L"search", L"windows", &n.windows);
  IniGetBool(&d, L"search", L"settings", &n.settings);
  IniGetBool(&d, L"search", L"commands", &n.commands);
  IniGetBool(&d, L"search", L"files", &n.files);
  IniGetBool(&d, L"search", L"include_folders", &n.folders);
  IniGetChoice(&d, L"search", L"web_engine", kWebs, 6, &n.web);
  wchar_t list[2048];
  if (IniGet(&d, L"search", L"hide", list, 2048)) n.hide = list;
  if (IniGet(&d, L"search", L"locations", list, 2048)) n.locations = list;
  IniFree(&d);
  n.hasPins = s.hasPins, n.unread = s.unread, n.since = s.since;
  n.pins = std::move(s.pins), n.used = std::move(s.used);
  s = std::move(n);
}

bool SaveEnabled(bool on) {
  const std::wstring dir = Roaming(L"LiteStart"), file = dir + L"\\settings.ini";
  CreateDirectoryW(dir.c_str(), nullptr);
  IniDoc d;
  IniInit(&d);
  const IniLoadResult r = LoadIni(&d, file);
  if (r == INI_BAD_ENCODING) MoveFileExW(file.c_str(), (file + L".bak").c_str(), MOVEFILE_REPLACE_EXISTING);
  if (r != INI_OK) IniLoadText(&d, kTemplate);
  bool was = !on;
  IniGetBool(&d, L"general", L"enabled", &was);
  const bool ok = r != INI_READ_ERROR && (was == on || (IniSetBool(&d, L"general", L"enabled", on) && IniSaveFile(&d, file.c_str())));
  IniFree(&d);
  if (!ok) LOG(L"settings.ini cannot be written: enabled=%d is lost", on);
  return ok;
}

// ---- state.json

enum class Read { Ok, Missing, Locked, Damaged };

static bool Pinned(Settings const& s, std::wstring const& app) {
  return std::ranges::any_of(s.pins, [&](Pin const& p) { return std::ranges::find(p.apps, app) != p.apps.end(); });
}

// j[key], or null when j is no object or has no such key.
static json const& At(json const& j, char const* key) {
  static const json none;
  const auto it = j.find(key);
  return it == j.end() ? none : *it;
}
static std::wstring Str(json const& j) { return j.is_string() ? Wide(j.get_ref<std::string const&>()) : L""; }
static uint64_t Number(json const& j) { return j.is_number_unsigned() ? j.get<uint64_t>() : 0; }

// Entries of the wrong shape are left out one by one, so one bad entry never costs the others.
static bool Parse(std::string const& text, Settings& s) {
  const json j = json::parse(text, nullptr, false);
  json const& pins = At(j, "pins");
  if (!j.is_object() || !(pins.is_null() || pins.is_array())) return false;
  s.since = Number(At(j, "since"));
  for (auto const& u : At(j, "used"))
    if (auto app = Str(At(u, "app")); !app.empty()) s.used.push_back({std::move(app), Number(At(u, "at"))});
  for (auto const& p : pins) {
    Pin pin{Str(At(p, "folder"))};
    for (auto const& a : At(p, "apps"))
      if (auto app = Str(a); !app.empty()) pin.apps.push_back(std::move(app));
    if (!pin.apps.empty()) s.pins.push_back(std::move(pin));
  }
  for (auto const& f : At(j, "favorites"))  // the Bar's own list until 0.11: "app:" and an app target, or a command
    if (const auto id = Str(f); id.starts_with(L"app:") && !Pinned(s, id.substr(4))) s.pins.push_back({L"", {id.substr(4)}});
  s.hasPins = pins.is_array() || !s.pins.empty();
  return true;
}

static Read ReadOnce(std::wstring const& file, Settings& s) {
  const HANDLE f = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (f == INVALID_HANDLE_VALUE) {
    const DWORD e = GetLastError();
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? Read::Missing : Read::Locked;
  }
  LARGE_INTEGER size{};
  std::string text;
  DWORD got = 0;
  bool ok = GetFileSizeEx(f, &size) && size.QuadPart < 16 << 20;
  if (ok) text.resize(size_t(size.QuadPart)), ok = ReadFile(f, text.data(), DWORD(text.size()), &got, nullptr) && got == text.size();
  CloseHandle(f);
  return !ok ? Read::Locked : Parse(text, s) ? Read::Ok : Read::Damaged;
}
static Read ReadFrom(std::wstring const& file, Settings& s, int tries) {
  Read r = ReadOnce(file, s);
  while (r == Read::Locked && --tries > 0) Sleep(50), r = ReadOnce(file, s);
  return r;
}

// Fills the pins and the used list of a new Settings. False when they are on disk but cannot be read now.
static bool LoadState(Settings& s, int tries) {
  const std::wstring file = Roaming(L"LiteStart\\state.json");
  Read r = ReadFrom(file, s, tries);
  if (r == Read::Ok) return true;
  if (r == Read::Damaged) {
    r = ReadFrom(file + L".bak", s, tries);  // the save before
    if (r == Read::Locked) return false;
    LOG(L"state.json is damaged and kept as state.json.damaged; the copy of the save before %s", r == Read::Ok ? L"takes its place" : L"is no better");
    MoveFileExW(file.c_str(), (file + L".damaged").c_str(), MOVEFILE_REPLACE_EXISTING);
  }
  if (r == Read::Missing || r == Read::Damaged) {
    r = ReadFrom(Roaming(L"NeonStart\\state.json"), s, tries);  // LiteStart's name until 0.11; that file stays as it is
    if (r == Read::Ok) LOG(L"pins taken over from NeonStart: %zu", s.pins.size());
  }
  if (r == Read::Ok) SaveState(s, true);  // now: uninstalling NeonTools may delete its file
  return r != Read::Locked;
}

Settings LoadSettings() {
  Settings s;
  ReloadSettings(s);
  if (!LoadState(s, 20)) {
    LOG(L"state.json is there but cannot be read; nothing is saved over it");
    s.unread = s.hasPins = true;  // hasPins: no first-run pins either
  }
  return s;
}

static std::mutex s_text, s_disk;   // s_disk is held while the file is written
static std::string s_want, s_have;  // the state to save, and what the file holds

static void WriteState() {
  std::lock_guard disk(s_disk);
  std::string now;
  {
    std::lock_guard l(s_text);
    now = s_want;
  }
  const std::wstring dir = Roaming(L"LiteStart"), file = dir + L"\\state.json", tmp = file + L".tmp";
  if (now == s_have && GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES) return;
  CreateDirectoryW(dir.c_str(), nullptr);
  const HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
  DWORD written = 0;
  bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, now.data(), DWORD(now.size()), &written, nullptr) && written == now.size() && FlushFileBuffers(f);
  if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
  if (ok) {
    CopyFileW(file.c_str(), (file + L".bak").c_str(), FALSE);
    // Replaced in one step: a crash leaves the old file or the new one, never half of one.
    for (int i = 0; !(ok = MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) && i < 10; ++i) Sleep(50);
  }
  if (ok) s_have = std::move(now);
  else LOG(L"state.json cannot be written (error %lu)", GetLastError());
}

void SaveState(Settings& s, bool wait) {
  if (s.unread) {  // the file could not be read at start: what it holds comes first, then what changed since
    Settings old;
    if (!LoadState(old, 1)) return;
    for (auto& p : s.pins)
      if (std::erase_if(p.apps, [&](auto const& app) { return Pinned(old, app); }); !p.apps.empty()) old.pins.push_back(std::move(p));
    for (auto& u : old.used)
      if (std::ranges::none_of(s.used, [&](auto const& x) { return x.first == u.first; })) s.used.push_back(std::move(u));
    s.pins = std::move(old.pins), s.hasPins = old.hasPins || !s.pins.empty(), s.since = std::max(s.since, old.since), s.unread = false;
  }
  json j{{"version", 1}};
  if (s.hasPins) {  // no "pins" key: the first start adds the first-run pins
    json pins = json::array();
    for (auto const& p : s.pins) {
      json apps = json::array();
      for (auto const& a : p.apps) apps.push_back(Utf8(a));
      json pin{{"apps", apps}};
      if (!p.folder.empty()) pin["folder"] = Utf8(p.folder);
      pins.push_back(pin);
    }
    j["pins"] = pins;
  }
  json used = json::array();
  for (auto const& [app, at] : s.used) used.push_back({{"app", Utf8(app)}, {"at", at}});
  j["used"] = used;
  if (s.since) j["since"] = s.since;
  {
    std::lock_guard l(s_text);
    s_want = j.dump(2);
  }
  if (wait) WriteState();
  else std::thread(WriteState).detach();
}
