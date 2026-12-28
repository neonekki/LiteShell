// LiteStart settings test: settings.ini, state.json, and what becomes of files that are locked, damaged or NeonStart's.
// Known folders are redirected to a scratch folder, so the real settings are never touched.
// Build and run from this folder's parent (x64 tools prompt):
//   cl /nologo /std:c++20 /EHsc /DUNICODE /D_UNICODE /DSHGetKnownFolderPath=TestKnownFolder /Ithird_party /I..\..\..\..\..\libs\litelib
//      tests\prefs_test.cpp prefs.cpp ..\..\..\..\..\libs\litelib\ini.cpp ole32.lib && prefs_test.exe <empty scratch folder>
#include "../litestart.h"
#include <shlobj.h>
#include <stdio.h>
#include <filesystem>
#include <fstream>
#include <string>

static std::wstring g_root;
extern "C" HRESULT __stdcall TestKnownFolder(REFKNOWNFOLDERID, DWORD, HANDLE, PWSTR* out) {
  const std::wstring p = g_root + L"\\Roaming";
  *out = (PWSTR)CoTaskMemAlloc((p.size() + 1) * sizeof(wchar_t));
  wcscpy_s(*out, p.size() + 1, p.c_str());
  return S_OK;
}

static int g_fail = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); g_fail++; } } while (0)

static bool Same(Settings const& a, Settings const& b) {
  bool pins = a.pins.size() == b.pins.size();
  for (size_t i = 0; pins && i < a.pins.size(); i++) pins = a.pins[i].folder == b.pins[i].folder && a.pins[i].apps == b.pins[i].apps;
  return pins && a.used == b.used && a.hasPins == b.hasPins && a.unread == b.unread && a.since == b.since && a.enabled == b.enabled && a.layout == b.layout &&
         a.style == b.style && a.material == b.material && a.compact == b.compact && a.mostUsed == b.mostUsed && a.recent == b.recent && a.windows == b.windows &&
         a.settings == b.settings && a.commands == b.commands && a.files == b.files && a.folders == b.folders && a.web == b.web && a.hide == b.hide &&
         a.locations == b.locations;
}

static std::string Get(std::wstring const& f) {
  std::ifstream in(f, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), {});
}
static void Put(std::wstring const& f, std::string const& text) { std::ofstream(f, std::ios::binary | std::ios::trunc) << text; }

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) return printf("usage: prefs_test <empty scratch folder>\n"), 2;
  g_root = argv[1];
  const std::wstring roam = g_root + L"\\Roaming\\LiteStart", ini = roam + L"\\settings.ini", state = roam + L"\\state.json";
  const std::wstring neon = g_root + L"\\Roaming\\NeonStart\\state.json";
  std::filesystem::create_directories(g_root + L"\\Roaming\\NeonStart");
  if (std::filesystem::exists(roam)) return printf("the scratch folder is not empty\n"), 2;

  // 1. nothing there: defaults, and reading writes nothing
  CHECK(Same(LoadSettings(), Settings{}));
  CHECK(!std::filesystem::exists(roam));

  // 2. turning LiteStart on writes a new file with that key alone
  CHECK(SaveEnabled(true));
  CHECK(LoadSettings().enabled && Get(ini).find("enabled=true") != std::string::npos && Get(ini).find("layout=") == std::string::npos);

  // 3. every key, a comment and an unknown key; turning LiteStart off changes that one value only
  const std::string text =
      "; my note\r\n[general]\r\nenabled=true ; yes\r\n[look]\r\nlayout=bar\r\nstyle=win11\r\nmaterial=mica_alt\r\ncompact=true\r\n[menu]\r\nmost_used=false\r\n"
      "show_recent=false\r\n[search]\r\nwindows=false\r\nsettings=false\r\ncommands=false\r\nfiles=false\r\ninclude_folders=false\r\nweb_engine=brave\r\n"
      "hide=*.log;temp*\r\nlocations=D:\\A;D:\\B\r\n[extra]\r\nmine=1\r\n";
  Put(ini, text);
  Settings all;
  all.enabled = all.compact = true;
  all.layout = Layout::Bar, all.style = Style::Win11, all.material = 2, all.web = 4;
  all.mostUsed = all.recent = all.windows = all.settings = all.commands = all.files = all.folders = false;
  all.hide = L"*.log;temp*", all.locations = L"D:\\A;D:\\B";
  CHECK(Same(LoadSettings(), all));
  CHECK(SaveEnabled(false));
  std::string off = text;
  CHECK(Get(ini) == off.replace(off.find("true"), 4, "false"));

  // 4. values of the alpha and nonsense read as the default, the others stay
  Put(ini, "[look]\r\nlayout=modern\r\nstyle=aero\r\nmaterial=glass\r\ncompact=true\r\n[search]\r\nweb_engine=ask\r\nfiles=0\r\nwindows=maybe\r\n");
  Settings some;
  some.compact = true, some.files = false;  // 0 counts as false
  CHECK(Same(LoadSettings(), some));

  // 5. a settings.ini another program holds is neither read as defaults nor written over
  {
    const HANDLE held = CreateFileW(ini.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    Settings now = all;
    ReloadSettings(now);
    CHECK(Same(now, all) && !SaveEnabled(true));
    CloseHandle(held);
    CHECK(Get(ini).find("enabled") == std::string::npos);
  }

  // 6. pins and the used list are read back; a reload of settings.ini leaves them alone
  Settings s = LoadSettings();
  s.hasPins = true, s.since = 5;
  s.pins = {{L"", {L"C:\\Windows\\notepad.exe"}}, {L"Tools", {L"a", L"\x00e9"}}};
  s.used = {{L"calc", 42}};
  SaveState(s, true);
  CHECK(Same(LoadSettings(), s));
  ReloadSettings(s);
  CHECK(Same(LoadSettings(), s));
  Settings more = s;
  more.pins.push_back({L"", {L"b"}});
  SaveState(more);  // by a thread, which the next one waits for
  more.pins.push_back({L"", {L"c"}});
  SaveState(more, true);
  CHECK(Same(LoadSettings(), more));

  // 7. a locked state.json: no first-run pins and no save over it; the first save that can read it keeps both
  {
    const std::string before = Get(state);
    const HANDLE held = CreateFileW(state.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    Settings now = LoadSettings();
    CHECK(now.unread && now.hasPins && now.pins.empty());
    now.pins = {{L"", {L"new"}}, {L"", {L"a"}}};
    now.used = {{L"new", 50}};
    SaveState(now, true);
    CHECK(now.unread);
    CloseHandle(held);
    CHECK(Get(state) == before);
    SaveState(now, true);
    CHECK(!now.unread && now.pins.size() == 5 && now.pins[1].folder == L"Tools" && now.pins[4].apps[0] == L"new");  // "a" is in Tools
    CHECK(now.used.size() == 2 && now.used[0].first == L"new" && Same(LoadSettings(), now));
    s = now;
  }

  // 8. a damaged state.json: the save before it takes over, and the damaged file is kept
  Settings later = s;
  later.pins.pop_back();
  SaveState(later, true);
  Put(state, Get(state).substr(0, 60));
  CHECK(Same(LoadSettings(), s));
  CHECK(std::filesystem::exists(state + L".damaged") && Same(LoadSettings(), s));
  Put(state, std::string(200, '\0'));
  Put(state + L".bak", "[]");
  CHECK(!LoadSettings().hasPins);  // nothing left to read: first-run pins

  // 9. one bad entry costs only itself
  Put(state, R"({"version":1,"since":"x","pins":[7,{"apps":["a",3]},{"folder":1,"apps":["b"]},{"folder":"F"}],"used":[{"app":"u"},{"at":3},"v"]})");
  s = LoadSettings();
  CHECK(s.pins.size() == 2 && s.pins[0].apps.size() == 1 && s.pins[1].apps[0] == L"b" && s.pins[1].folder.empty() && s.used.size() == 1 && s.since == 0);
  Put(state, R"({"pins":[]})");
  CHECK(LoadSettings().hasPins && LoadSettings().pins.empty());  // the user unpinned everything

  // 10. NeonStart's pins, favorites and used list move over once, and its file stays as it is
  const std::string old = R"({"version":1,"pins":[{"apps":["a"]},{"folder":"F","apps":["b","c"]}],"used":[{"app":"a","at":9}],)"
                          R"("favorites":["app:c","cmd:empty_trash","app:d","app:a"],"aliases":{"app:a":"x"}})";
  Put(neon, old);
  CHECK(LoadSettings().pins.empty());  // LiteStart has its own
  std::filesystem::remove(state);
  s = LoadSettings();
  CHECK(s.hasPins && s.pins.size() == 3 && s.pins[1].folder == L"F" && s.pins[2].apps[0] == L"d" && s.used.size() == 1);
  CHECK(Get(neon) == old && Get(state).find("favorites") == std::string::npos);
  std::filesystem::remove(neon);
  CHECK(Same(LoadSettings(), s));  // saved at once: uninstalling NeonTools takes the old file away

  printf(g_fail ? "%d FAILED\n" : "ALL PASSED\n", g_fail);
  return g_fail;
}
