// The app, recent and most used lists, loaded on a worker thread, and starting things without holding up the menu.
#include "ui.h"
#include <shellapi.h>
#include <shlobj.h>
#include "common/protocol.h"

int AppIndex(std::wstring const& target) {
  for (size_t i = 0; i < g.apps.size(); ++i)
    if (g.apps[i].target == target) return int(i);
  return -1;
}

// For the search ranking, and Recent and most used when shown: debloated PCs often turn Windows' recent files off. Kept local.
static void Used(std::wstring const& target) {
  if (!target.starts_with(L"shell:AppsFolder\\")) return;
  FILETIME now;
  GetSystemTimeAsFileTime(&now);
  auto& used = g.set.used;
  std::erase_if(used, [&](auto const& u) { return u.first == target; });
  used.insert(used.begin(), {target, uint64_t(now.dwHighDateTime) << 32 | now.dwLowDateTime});
  if (used.size() > 40) used.resize(40);  // search ranks by it
  if (g.shown || g.closing) g.saveUsed = true;  // written once the menu has closed, so the disk never delays a launch
  else SaveState(g.set);
  g.outdated = true;
}

std::vector<Entry> RecentItems(size_t most) {
  std::vector<Entry> all = g.recent;
  for (auto const& [target, time] : g.set.used)
    if (int i = AppIndex(target); i >= 0) {
      Entry e = g.apps[i];
      e.time = time;
      e.when = Ago({DWORD(time), DWORD(time >> 32)});
      all.push_back(std::move(e));
    }
  std::stable_sort(all.begin(), all.end(), [](Entry const& a, Entry const& b) { return a.time > b.time; });
  if (all.size() > most) all.resize(most);
  return all;
}

// Windows' UserAssist run counts, plus apps opened from here: Windows does not count those on every PC.
static bool IsClutterName(std::wstring_view name) {
  std::wstring l(name);
  CharLowerBuffW(l.data(), DWORD(l.size()));
  for (auto w : {L"uninstall", L"readme", L"release notes", L"help", L"license", L"manual"})
    if (l.find(w) != l.npos) return true;
  return false;
}

std::vector<int> MostUsed(size_t most) {
  std::map<std::wstring, int> index;  // lowercase AppsFolder id -> g.apps index
  constexpr std::wstring_view prefix = L"shell:AppsFolder\\";
  for (size_t i = 0; i < g.apps.size(); ++i) {
    std::wstring id = g.apps[i].target.substr(prefix.size());
    CharLowerBuffW(id.data(), DWORD(id.size()));
    index[id] = int(i);
  }
  std::map<int, std::pair<uint32_t, uint64_t>> score;  // runs, last run
  for (auto u : g.usage) {
    if (u.time < g.set.since) continue;  // the list was reset after it
    CharLowerBuffW(u.id.data(), DWORD(u.id.size()));
    if (auto it = index.find(u.id); it != index.end()) {
      auto& [runs, last] = score[it->second];
      runs += u.count, last = std::max(last, u.time);
    }
  }
  for (size_t k = 0; k < std::min<size_t>(g.set.used.size(), 8); ++k)
    if (int i = AppIndex(g.set.used[k].first); i >= 0) {
      auto& [runs, last] = score[i];
      runs += uint32_t(8 - k), last = std::max(last, g.set.used[k].second);
    }
  std::vector<int> out;
  const bool skipPins = !(Classic() && Lite());
  for (auto& [i, s] : score)
    if ((!skipPins || !Pinned(g.apps[i].target)) && !IsClutterName(g.apps[i].name)) out.push_back(i);  // pins are on top when shown
  std::sort(out.begin(), out.end(), [&](int a, int b) { return score[a] > score[b]; });
  if (out.size() > most) out.resize(most);
  return out;
}

// Windows says when an app is added, removed or updated, Store apps included. Registered once per explorer, which sends these.
void WatchApps() {
  static DWORD watched = 0;
  DWORD pid = 0;
  GetWindowThreadProcessId(FindWindowW(L"Shell_TrayWnd", nullptr), &pid);
  PIDLIST_ABSOLUTE folder = nullptr;
  if ((pid && pid == watched) || FAILED(SHGetKnownFolderIDList(FOLDERID_AppsFolder, 0, nullptr, &folder))) return;
  const SHChangeNotifyEntry entry{folder, FALSE};
  if (SHChangeNotifyRegister(g.hwnd, SHCNRF_ShellLevel | SHCNRF_NewDelivery, SHCNE_UPDATEDIR | SHCNE_UPDATEITEM | SHCNE_CREATE | SHCNE_DELETE,
                             WM_APP_APPS, 1, &entry))
    watched = pid;
  else LOG(L"no app change notices; the app list reloads hourly");
  CoTaskMemFree(folder);
}

static ULONGLONG s_listedAt = 0;  // tick count of the last full load
static uint64_t s_recentAt = 0;   // when Windows last wrote a recent file, at the last load

static uint64_t RecentAt() {
  WIN32_FILE_ATTRIBUTE_DATA files{};
  wchar_t dir[MAX_PATH];
  if (g.set.recent && SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_RECENT, nullptr, 0, dir))) GetFileAttributesExW(dir, GetFileExInfoStandard, &files);
  return uint64_t(files.ftLastWriteTime.dwHighDateTime) << 32 | files.ftLastWriteTime.dwLowDateTime;
}
bool ListsOutdated() {
  if (GetTickCount64() - s_listedAt > 3600'000) g.stale = true;  // in case a notice was missed
  return g.stale || UsageChanged() || RecentAt() != s_recentAt;
}

void StartLoad() {
  if (g.loading) return void(g.again = true);
  g.loading = true;
  const bool full = std::exchange(g.stale, false) || g.apps.empty();  // else only run counts and recent files
  s_recentAt = RecentAt();
  const bool needTree = Classic() && Lite(), needPlaces = Classic(), needPlaceIcons = Classic() && !Lite();
  std::thread([full, old = g.apps, oldPlaces = needPlaces ? g.places : std::vector<PlaceItem>{}, oldTree = needTree ? g.tree : std::vector<Node>{},
               needTree, needPlaces, needPlaceIcons, px = g.iconPx, hwnd = g.hwnd, since = g.set.since, recent = g.set.recent]() mutable {
    if (!old.empty()) {  // a reload while closed runs slowly on an efficient core; idle priority could starve it while it holds the heap's lock
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
      THREAD_POWER_THROTTLING_STATE slow{THREAD_POWER_THROTTLING_CURRENT_VERSION, THREAD_POWER_THROTTLING_EXECUTION_SPEED, THREAD_POWER_THROTTLING_EXECUTION_SPEED};
      SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &slow, sizeof slow);
    }
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    std::unique_ptr<Loaded> loaded;
    try {
      auto prev = std::move(old);  // released before the apartment closes
      auto prevTree = std::move(oldTree);
      auto prevPlaces = std::move(oldPlaces);
      auto usage = LoadUsage();
      loaded.reset(new Loaded{LoadApps(prev, px, since, full, usage), recent ? LoadRecent(8, px) : std::vector<Entry>{}});
      loaded->full = full;
      loaded->usage = std::move(usage);
      if (needTree) loaded->tree = full || prevTree.empty() ? LoadPrograms(prevTree, loaded->apps, px) : std::move(prevTree);
      if (needPlaces) loaded->places = prevPlaces.empty() || (needPlaceIcons && !prevPlaces[0].icon) ? LoadPlaces(px, needPlaceIcons) : std::move(prevPlaces);
    } catch (...) {
      LogError(L"loading the apps");
    }
    if (PostMessageW(hwnd, WM_APP_LOADED, 0, LPARAM(loaded.get()))) loaded.release();
    loaded.reset();
    winrt::uninit_apartment();
  }).detach();
}

static bool Same(std::vector<Entry> const& a, std::vector<Entry> const& b) {
  return std::ranges::equal(a, b, [](Entry const& x, Entry const& y) { return x.name == y.name && x.target == y.target && x.when == y.when; });
}

static bool Same(std::vector<Node> const& a, std::vector<Node> const& b) {
  return std::ranges::equal(a, b, [](Node const& x, Node const& y) { return x.e.name == y.e.name && x.e.target == y.e.target && Same(x.kids, y.kids); });
}

void TakeLoaded(std::unique_ptr<Loaded> loaded) {
  g.loading = false;
  if (std::exchange(g.again, false)) StartLoad();
  if (!loaded) return;
  if (loaded->full) s_listedAt = GetTickCount64();
  // Run counts change with every program started; only the most used list shows them.
  const bool sameUse = !g.set.mostUsed || std::ranges::equal(g.usage, loaded->usage, [](Usage const& x, Usage const& y) { return x.id == y.id && x.count == y.count; });
  const bool placesNew = g.places.empty() && !loaded->places.empty();
  const bool changed = placesNew || !sameUse || !Same(g.apps, loaded->apps) || !Same(g.recent, loaded->recent) || !Same(g.tree, loaded->tree);
  g.apps = std::move(loaded->apps);
  g.recent = std::move(loaded->recent);
  g.tree = std::move(loaded->tree);
  g.usage = std::move(loaded->usage);
  if (!loaded->tasks.empty()) g.tasks = std::move(loaded->tasks);
  if (!loaded->places.empty()) g.places = std::move(loaded->places);
  if (!g.set.hasPins && !g.apps.empty()) FirstRunPins();
  if (placesNew) g.dirty = true;
  if (changed) g.outdated = true;
  if (std::exchange(g.showOnLoad, false)) Show();
  else if (placesNew && g.shown && !g.pressed) Rebuild();
  else if (g.outdated && g.shown && !g.pressed) Refresh();
  if (!g.shown && !g.closing) ScheduleTrim();
}

// ---- off the UI thread

void Background(std::function<void()> job) {
  std::thread([job = std::move(job)] {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    try {
      job();
    } catch (...) {
      LogError(L"in the background");
    }
    winrt::uninit_apartment();
  }).detach();
}

void OnUi(std::function<void()> call) {
  auto f = std::make_unique<std::function<void()>>(std::move(call));
  if (PostMessageW(g.hwnd, WM_APP_CALL, 0, LPARAM(f.get()))) f.release();
}

// Tells the user something in the footer. A failure opens the menu again: Windows' own message is off.
static void Tell(std::wstring const& text, bool bad) {
  if (bad && !g.shown) Show(g.mon);
  if (g.shown) Say(text, bad);
}

static void Start(Result const& r, Act act) {
  Run(g.hwnd, WM_APP_DONE, r, act);  // before the menu closes: it may still hand the foreground on
  const bool stays = act == Act::Recycle || act == Act::Close || (act == Act::Open && (r.kind == Kind::Calc || r.kind == Kind::Process || r.kind == Kind::Command));
  if (!stays) Hide();
}

void Do(Result const& r, Act act) {
  if (r.kind == Kind::Command) {  // those with a view of their own
    if (r.target == L"search_files") return SetView(View::Files);
    if (r.target == L"kill_process") return SetView(View::Processes);
    if (r.target == L"open_settings") return OpenHub();
  }
  if (!r.confirm || act != Act::Open) return Start(r, act);
  if (Visible() == Find) return AskConfirm(r);
  OpenMenu({{r.kind == Kind::Process ? L"\xE711" : L"\xE74D", {}, r.kind == Kind::Process ? L"End " + r.name : r.name, [r] { Start(r, Act::Open); }, nullptr, {VK_RETURN}, false, true},
            {L"\xE72B", {}, L"Cancel", nullptr, nullptr, {VK_ESCAPE}}}, true);
}

void Open(std::wstring const& name, std::wstring const& target, Act act) { Do({Kind::App, name, {}, target}, act); }

void TakeDone(std::unique_ptr<Done> done) {
  Result const& r = done->r;
  if (!done->ok) LOG(L"%s: failed. %s", r.name.c_str(), done->text.c_str());
  std::wstring text = done->text;
  if (done->ok && r.kind == Kind::App && (done->act == Act::Open || done->act == Act::Admin)) Used(r.target);
  if (done->ok && done->act == Act::Recycle) {
    for (auto* list : {&g.files, &g.recentFiles}) std::erase_if(*list, [&](Result const& f) { return f.target == r.target; });
    text = r.name + L" is in the Recycle Bin";
    UpdateResults();
  } else if (done->ok && r.kind == Kind::Window && done->act == Act::Close) {
    std::erase_if(g.windows, [&](OpenWindow const& w) { return std::to_wstring(uintptr_t(w.hwnd)) == r.target; });
    text = L"Closed " + r.name;
    UpdateResults();
  } else if (done->ok && r.kind == Kind::Process) {
    std::erase_if(g.procs, [&](ProcInfo const& p) { return std::to_wstring(p.pid) == r.target; });
    text = L"Ended " + r.name;
    UpdateResults();
  }
  if (!text.empty()) Tell(text, !done->ok);
}
void OpenHub() {
  AllowSetForegroundWindow(ASFW_ANY);
  Hide();
  if (HWND lited = FindWindowW(LITESNIP_DAEMON_WINDOW_CLASS, nullptr)) {
    PostMessageW(lited, RegisterWindowMessageW(LITESNIP_COMMAND_MESSAGE), LITED_CMD_OPEN_HUB, LITE_PAGE_START);
    return;
  }
  Background([] {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring hub(exe);
    for (int up = 0; up < 2; ++up) hub.resize(hub.find_last_of(L'\\'));
    hub += L"\\Hub\\LiteShell.exe";
    if (const DWORD error = Launch(hub, false, L"--page start")) {
      LOG(L"could not start %s (error %lu)", hub.c_str(), error);
      OnUi([] { Tell(L"Could not open LiteShell Hub", true); });
    }
  });
}
