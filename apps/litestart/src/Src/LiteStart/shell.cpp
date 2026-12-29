// Apps, open windows, recent files, launching, power actions and the signed-in user.
#include "litestart.h"
#include <appmodel.h>
#include <dwmapi.h>
#include <propkey.h>
#include <shlobj.h>
#include <powrprof.h>
#include <sddl.h>
#define SECURITY_WIN32
#include <security.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>

using namespace winrt;

// Search's frequency bonus for each app: 60 per doubling of the run count, less when the last run is a week or a month old.
static void Weigh(std::vector<Entry>& apps, uint64_t since, std::vector<Usage> const& usage) {
  auto lower = [](std::wstring s) { return CharLowerBuffW(s.data(), DWORD(s.size())), s; };
  std::map<std::wstring, Usage> seen;
  for (auto& u : usage) seen[lower(u.id)] = u;
  FILETIME ft;
  GetSystemTimeAsFileTime(&ft);
  const uint64_t now = uint64_t(ft.dwHighDateTime) << 32 | ft.dwLowDateTime, day = 864'000'000'000;
  constexpr size_t prefix = std::wstring_view(L"shell:AppsFolder\\").size();
  for (auto& e : apps)
    if (auto u = seen.find(lower(e.target.substr(prefix))); u != seen.end() && u->second.time > since) {
      const uint64_t age = now > u->second.time ? (now - u->second.time) / day : 0;
      e.use = int(std::min(300., 60 * std::log2(1. + u->second.count)) * (age <= 7 ? 1 : age <= 30 ? .6 : .25));
    }
}

std::vector<Entry> LoadApps(std::vector<Entry> const& old, int iconPx, uint64_t since, bool full, std::vector<Usage> const& usage) {
  if (!full) {
    std::vector<Entry> same = old;
    for (auto& e : same) e.use = 0;
    Weigh(same, since, usage);
    return same;
  }
  auto wic = create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  std::map<std::wstring, Bitmap> known;
  for (auto& e : old) known[e.target] = e.icon;
  std::vector<Entry> apps;
  com_ptr<IShellItem> folder;
  com_ptr<IEnumShellItems> items;
  if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(folder.put()))) ||
      FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(items.put()))))
    return old;
  for (com_ptr<IShellItem> it; items->Next(1, it.put(), nullptr) == S_OK; it = nullptr) {
    PWSTR name = nullptr, parse = nullptr;
    if (SUCCEEDED(it->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && SUCCEEDED(it->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &parse))) {
      const std::wstring_view p = parse;  // web links ("Samples for Desktop Apps"): http(s) or a .url file; steam:// games stay
      if (p.starts_with(L"http:") || p.starts_with(L"https:") ||
          (p.size() > 4 && CompareStringOrdinal(p.data() + p.size() - 4, 4, L".url", 4, TRUE) == CSTR_EQUAL)) {
        CoTaskMemFree(name);
        CoTaskMemFree(parse);
        continue;
      }
      Entry e{name, L"shell:AppsFolder\\" + std::wstring(parse)};  // launches Win32 and Store apps alike
      auto k = known.find(e.target);
      e.icon = k != known.end() && k->second ? k->second : IconOf(wic.get(), it.get(), iconPx);
      apps.push_back(std::move(e));
    }
    CoTaskMemFree(name);
    CoTaskMemFree(parse);
  }
  std::sort(apps.begin(), apps.end(), [](Entry const& a, Entry const& b) {
    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE, a.name.c_str(), -1, b.name.c_str(), -1, nullptr, nullptr, 0) ==
           CSTR_LESS_THAN;
  });
  Weigh(apps, since, usage);
  return apps;
}

std::wstring Ago(FILETIME ft) {
  FILETIME now;
  GetSystemTimeAsFileTime(&now);
  auto ticks = [](FILETIME f) { return (int64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 10'000'000; };
  int64_t s = std::max<int64_t>(0, ticks(now) - ticks(ft));
  auto say = [](int64_t n, wchar_t const* unit) {
    return std::to_wstring(n) + L" " + unit + (n == 1 ? L"" : L"s") + L" ago";
  };
  if (s < 60) return L"Just now";
  if (s < 3600) return say(s / 60, L"minute");
  if (s < 86400) return say(s / 3600, L"hour");
  return say(s / 86400, L"day");
}

std::vector<Entry> LoadRecent(size_t count, int iconPx) {
  auto wic = create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  PWSTR dir = nullptr;
  std::vector<std::pair<FILETIME, std::wstring>> links;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Recent, 0, nullptr, &dir))) {
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((std::wstring(dir) + L"\\*.lnk").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
      do links.push_back({fd.ftLastWriteTime, std::wstring(dir) + L"\\" + fd.cFileName});
      while (FindNextFileW(find, &fd));
      FindClose(find);
    }
  }
  CoTaskMemFree(dir);
  std::sort(links.begin(), links.end(), [](auto& a, auto& b) { return CompareFileTime(&a.first, &b.first) > 0; });
  std::vector<Entry> recent;
  for (auto& [time, path] : links) {
    if (recent.size() == count) break;
    com_ptr<IShellItem2> item;
    PWSTR name = nullptr, file = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(item.put()))) &&
        SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && SUCCEEDED(item->GetString(PKEY_Link_TargetParsingPath, &file)) &&
        file[0] && file[1] == L':' && !Hidden(name))  // on a drive: asking a server that is gone takes seconds
      if (const DWORD attr = GetFileAttributesW(file); attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY))
        recent.push_back({name, file, Ago(time), IconOf(wic.get(), item.get(), iconPx), uint64_t(time.dwHighDateTime) << 32 | time.dwLowDateTime});
    CoTaskMemFree(name);
    CoTaskMemFree(file);
  }
  return recent;
}

static bool Less(std::wstring const& a, std::wstring const& b) {
  return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS, a.c_str(), -1, b.c_str(), -1, nullptr, nullptr, 0) ==
         CSTR_LESS_THAN;
}

static void Index(std::vector<Node> const& nodes, std::map<std::wstring, Entry const*>& out) {
  for (auto& n : nodes) out[n.e.target] = &n.e, Index(n.kids, out);
}

// Adds dir's shortcuts and folders to `into`. A folder already there from the other Programs folder takes the contents of both.
static void Walk(std::wstring const& dir, std::vector<Node>& into, IWICImagingFactory* wic, int px, std::map<std::wstring, Entry const*> const& known,
                 std::map<std::wstring_view, Entry const*> const& byName) {
  WIN32_FIND_DATAW fd;
  HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &fd);
  if (find == INVALID_HANDLE_VALUE) return;
  com_ptr<IShellItem> parent;  // made for the first new path
  do {
    const std::wstring_view file = fd.cFileName;
    const bool folder = fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
    auto ext = [&](wchar_t const* e) {
      const size_t n = wcslen(e);
      return file.size() > n && CompareStringOrdinal(file.data() + file.size() - n, int(n), e, int(n), TRUE) == CSTR_EQUAL;
    };
    if (file == L"." || file == L".." || (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) || (!folder && (ext(L".ini") || ext(L".url"))))
      continue;  // desktop.ini, and web links as in LoadApps
    const std::wstring path = dir + L"\\" + fd.cFileName;
    com_ptr<IShellItem> item;
    std::wstring label;
    const auto k = known.find(path);
    const bool cached = k != known.end() && k->second->icon;
    if (cached) {  // a reload asks the shell only about new paths: parsing them all took 0.4 s
      label = k->second->name;
    } else {
      PWSTR name = nullptr;  // the shell's name: localized, no .lnk
      if (!parent) SHCreateItemFromParsingName(dir.c_str(), nullptr, IID_PPV_ARGS(parent.put()));
      if (!parent || FAILED(SHCreateItemFromRelativeName(parent.get(), fd.cFileName, nullptr, IID_PPV_ARGS(item.put()))) ||  // 4x faster than the full path
          FAILED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)))
        continue;
      label = name;
      CoTaskMemFree(name);
    }
    auto same = std::find_if(into.begin(), into.end(), [&](Node const& n) {
      return n.folder == folder && CompareStringOrdinal(n.e.name.c_str(), -1, label.c_str(), -1, TRUE) == CSTR_EQUAL;
    });
    if (same != into.end() && !folder) continue;  // the same shortcut in both Programs folders
    Node* node = same != into.end() ? &*same : nullptr;
    if (!node) {
      node = &into.emplace_back(Node{{label, path}, {}, folder});
      const auto a = folder ? byName.end() : byName.find(label);  // All apps has this icon already: 1 bitmap for both lists
      node->e.icon = cached ? k->second->icon : a != byName.end() && a->second && a->second->icon ? a->second->icon : IconOf(wic, item.get(), px);
    }
    if (folder) Walk(path, node->kids, wic, px, known, byName);
  } while (FindNextFileW(find, &fd));
  FindClose(find);
}

static void Order(std::vector<Node>& nodes) {  // empty folders out; shortcuts first, then folders, each A to Z
  std::erase_if(nodes, [](Node const& n) { return n.folder && n.kids.empty(); });
  std::sort(nodes.begin(), nodes.end(), [](Node const& a, Node const& b) { return a.folder != b.folder ? b.folder : Less(a.e.name, b.e.name); });
  for (auto& n : nodes) Order(n.kids);
}

std::vector<Node> LoadPrograms(std::vector<Node> const& old, std::vector<Entry> const& apps, int iconPx) {
  auto wic = create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  std::map<std::wstring, Entry const*> known;
  Index(old, known);
  std::map<std::wstring_view, Entry const*> byName;  // null: two apps share the name
  for (auto& a : apps)
    if (auto [it, added] = byName.try_emplace(a.name, &a); !added) it->second = nullptr;
  std::vector<Node> tree;
  for (auto id : {&FOLDERID_Programs, &FOLDERID_CommonPrograms}) {
    PWSTR dir = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(*id, 0, nullptr, &dir))) Walk(dir, tree, wic.get(), iconPx, known, byName);
    CoTaskMemFree(dir);
  }
  for (auto& a : apps)  // Store apps have no shortcut file
    if (IsPackaged(a.target)) tree.push_back({a});
  Order(tree);
  return tree;
}

constexpr wchar_t kUserAssist[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\UserAssist\\{CEBFF5CD-ACE2-4F4F-9178-9926F41749EA}\\Count";
static std::atomic<uint64_t> s_usageAt;  // when Windows had last written the key at the last LoadUsage
static uint64_t WrittenAt(HKEY key) {
  FILETIME t{};
  RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &t);
  return uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime;
}
bool UsageChanged() {
  HKEY key;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, kUserAssist, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
  const uint64_t at = WrittenAt(key);
  RegCloseKey(key);
  return at != s_usageAt;
}

std::vector<Usage> LoadUsage() {
  std::vector<Usage> out;
  DWORD track = 1, size = sizeof track;  // Settings > Privacy > General: "Let Windows improve Start and search results by tracking app launches"
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", L"Start_TrackProgs", RRF_RT_REG_DWORD, nullptr,
               &track, &size);
  HKEY key;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, kUserAssist, 0, KEY_READ, &key) != ERROR_SUCCESS) return out;
  s_usageAt = WrittenAt(key);
  if (!track) return RegCloseKey(key), out;
  wchar_t name[1024];
  BYTE data[72];  // Windows 7 and later: run count at 4, last run FILETIME at 60
  for (DWORD i = 0;; ++i) {
    DWORD n = ARRAYSIZE(name), bytes = sizeof data;
    const LSTATUS r = RegEnumValueW(key, i, name, &n, nullptr, nullptr, data, &bytes);
    if (r == ERROR_NO_MORE_ITEMS) break;
    if (r != ERROR_SUCCESS || bytes < 68) continue;  // a longer or shorter record is not an app
    for (wchar_t* c = name; *c; ++c)  // value names are ROT13
      if ((*c | 32) >= L'a' && (*c | 32) <= L'z') *c = wchar_t((*c | 32) <= L'm' ? *c + 13 : *c - 13);
    Usage u{name};
    memcpy(&u.count, data + 4, sizeof u.count);
    memcpy(&u.time, data + 60, sizeof u.time);
    if (u.count) out.push_back(std::move(u));
  }
  RegCloseKey(key);
  return out;
}

// ---- open windows

struct Program {
  std::wstring name;
  Bitmap icon;
};
// The program a window belongs to: the app with its app ID, the app it is named after (Steam's window is a helper's), or else
// what its exe file says. Kept, so each file is looked up once.
static Program ProgramOf(HWND h, wchar_t const* title, HANDLE process, std::wstring const& exe, std::vector<Entry> const& apps, IWICImagingFactory* wic, int px) {
  static std::mutex lock;
  static std::map<std::wstring, Program> known;
  std::wstring id;
  com_ptr<IPropertyStore> store;
  PROPVARIANT v{};
  if (SUCCEEDED(SHGetPropertyStoreForWindow(h, IID_PPV_ARGS(store.put()))) && SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &v)) && v.vt == VT_LPWSTR) id = v.pwszVal;
  PropVariantClear(&v);
  wchar_t own[APPLICATION_USER_MODEL_ID_MAX_LENGTH];
  UINT32 n = ARRAYSIZE(own);
  if (id.empty() && process && GetApplicationUserModelId(process, &n, own) == ERROR_SUCCESS) id = own;
  if (id.empty() && exe.ends_with(L"\\explorer.exe")) id = L"Microsoft.Windows.Explorer";
  id.insert(0, L"shell:AppsFolder\\");
  for (auto& a : apps)
    if (!_wcsicmp(a.target.c_str(), id.c_str())) return {a.name, a.icon};
  for (auto& a : apps)
    if (!_wcsicmp(a.name.c_str(), title)) return {a.name, a.icon};
  std::lock_guard l(lock);
  auto [it, added] = known.try_emplace(exe);
  if (!added || exe.empty()) return it->second;
  Program& p = it->second;
  p.name = exe.substr(exe.rfind(L'\\') + 1);
  if (p.name.ends_with(L".exe")) p.name.resize(p.name.size() - 4);
  com_ptr<IShellItem2> item;
  PWSTR name = nullptr;
  if (SUCCEEDED(SHCreateItemFromParsingName(exe.c_str(), nullptr, IID_PPV_ARGS(item.put())))) {
    if (SUCCEEDED(item->GetString(PKEY_FileDescription, &name)) && *name) p.name = name;
    CoTaskMemFree(name);
    p.icon = IconOf(wic, item.get(), px);
  }
  return p;
}

// Alt+Tab's rules: on screen or minimized, with a title, no tool window, and no window of another one that is shown itself.
// Cloaked: suspended Store apps, and windows on another virtual desktop, which Alt+Tab leaves out by default too.
static bool InAltTab(HWND h) {
  const LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
  const HWND owner = GetWindow(h, GW_OWNER);
  DWORD cloaked = 0;
  return IsWindowVisible(h) && GetWindowTextLengthW(h) &&
         (ex & WS_EX_APPWINDOW || (!(ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) && !(owner && IsWindowVisible(owner)))) &&
         !GetPropW(h, L"ITaskList_Deleted") &&  // ITaskbarList::DeleteTab
         (FAILED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) || !cloaked);
}

std::vector<OpenWindow> ListWindows(std::vector<Entry> const& apps, int iconPx) {
  auto wic = create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  std::vector<HWND> found;
  EnumWindows([](HWND h, LPARAM p) -> BOOL {  // top to bottom, so the last used come first
    if (InAltTab(h)) reinterpret_cast<std::vector<HWND>*>(p)->push_back(h);
    return TRUE;
  }, LPARAM(&found));
  std::vector<OpenWindow> out;
  for (HWND h : found) {
    wchar_t title[512], exe[1024];
    DWORD pid = 0, n = ARRAYSIZE(exe);
    GetWindowThreadProcessId(h, &pid);
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process || !QueryFullProcessImageNameW(process, 0, exe, &n)) *exe = 0;
    std::wstring path = exe;
    CharLowerBuffW(path.data(), DWORD(path.size()));
    if (pid != GetCurrentProcessId() && !path.ends_with(L"\\liteshell.exe") && GetWindowTextW(h, title, ARRAYSIZE(title))) {
      Program p = ProgramOf(h, title, process, path, apps, wic.get(), iconPx);
      out.push_back({h, title, std::move(p.name), std::move(p.icon)});
    }
    if (process) CloseHandle(process);
  }
  return out;
}

// ---- launching

DWORD Execute(SHELLEXECUTEINFOW& sei) {
  sei.cbSize = sizeof sei;
  sei.fMask |= SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;  // no async: the thread ends right after. No UI: the menu says what went wrong
  sei.nShow = SW_SHOWNORMAL;
  if (ShellExecuteExW(&sei)) return 0;
  if (GetLastError() == ERROR_NO_ASSOCIATION) {  // Windows' "How do you want to open this file?" is UI too
    sei.fMask &= ~SEE_MASK_FLAG_NO_UI;
    if (ShellExecuteExW(&sei)) return 0;
  }
  return GetLastError() ? GetLastError() : ERROR_GEN_FAILURE;
}

DWORD Launch(std::wstring const& target, bool admin, std::wstring const& args, std::wstring const& folder) {
  SHELLEXECUTEINFOW sei{};
  sei.lpFile = target.c_str();
  sei.lpVerb = admin ? L"runas" : nullptr;
  sei.lpParameters = args.empty() ? nullptr : args.c_str();
  sei.lpDirectory = folder.empty() ? nullptr : folder.c_str();
  return Execute(sei);
}

bool IsPackaged(std::wstring const& target) { return target.find(L'!') != target.npos; }  // Store apps: Family!App

DWORD OpenLocation(std::wstring const& target) {
  std::wstring path = target;
  constexpr std::wstring_view apps = L"shell:AppsFolder\\";
  if (target.starts_with(apps)) {
    path.clear();
    winrt::com_ptr<IShellItem2> item;
    PWSTR link = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(item.put()))) &&
        SUCCEEDED(item->GetString(PKEY_Link_TargetParsingPath, &link)))
      path = link;
    CoTaskMemFree(link);
    std::wstring id = target.substr(apps.size());
    GUID folder;
    PWSTR base = nullptr;  // desktop apps without an app ID: {known folder}\relative\path.exe
    const size_t close = id.find(L'}');
    if (path.empty() && id.starts_with(L'{') && close != id.npos && SUCCEEDED(CLSIDFromString(id.substr(0, close + 1).c_str(), &folder)) &&
        SUCCEEDED(SHGetKnownFolderPath(folder, 0, nullptr, &base)))
      path = base + id.substr(close + 1);
    CoTaskMemFree(base);
  }
  PIDLIST_ABSOLUTE pidl = nullptr;
  if (path.empty() || FAILED(SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr))) return ERROR_FILE_NOT_FOUND;
  const HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
  CoTaskMemFree(pidl);
  return SUCCEEDED(hr) ? 0 : ERROR_GEN_FAILURE;
}

DWORD OpenInTerminal(std::wstring const& path) {
  const DWORD attr = GetFileAttributesW(path.c_str());
  std::wstring dir = path;
  if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) dir.resize(std::min(dir.size(), dir.find_last_of(L"\\/")));
  if (dir.ends_with(L':')) dir += L'\\';
  wchar_t found[MAX_PATH];
  if (SearchPathW(nullptr, L"wt.exe", nullptr, MAX_PATH, found, nullptr)) return Launch(found, false, L"-d " + QuoteArg(dir), dir);
  return Launch(L"powershell.exe", false, {}, dir);
}

DWORD MoveToRecycleBin(std::wstring const& path) {
  const std::wstring list = path + L'\0';  // a list of one, which ends with an empty name
  SHFILEOPSTRUCTW op{};
  op.wFunc = FO_DELETE;
  op.pFrom = list.c_str();
  op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING | FOF_SILENT | FOF_NOERRORUI;  // Windows asks when the file is too big for the bin
  const int error = SHFileOperationW(&op);
  return error ? error : op.fAnyOperationsAborted ? ERROR_CANCELLED : 0;
}

static void EnableShutdownPrivilege() {
  HANDLE token;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token)) return;
  TOKEN_PRIVILEGES tp{1};
  LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid);
  tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
  AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
  CloseHandle(token);
}

static bool FastStartup() {
  DWORD on = 0, size = sizeof on;
  RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Power", L"HiberbootEnabled",
               RRF_RT_REG_DWORD, nullptr, &on, &size);
  return on != 0;
}

void DoPower(Power p) {
  constexpr DWORD reason = SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED;
  switch (p) {
    case Power::Lock: LockWorkStation(); break;
    case Power::SignOut: ExitWindowsEx(EWX_LOGOFF, reason); break;
    case Power::Sleep: SetSuspendState(FALSE, FALSE, FALSE); break;
    case Power::Hibernate: SetSuspendState(TRUE, FALSE, FALSE); break;
    case Power::Restart:
      EnableShutdownPrivilege();
      ExitWindowsEx(EWX_REBOOT, reason);
      break;
    case Power::ShutDown:  // like the stock menu: hybrid shutdown when Fast Startup is on
      EnableShutdownPrivilege();
      ExitWindowsEx(EWX_SHUTDOWN | EWX_POWEROFF | (FastStartup() ? EWX_HYBRID_SHUTDOWN : 0), reason);
      break;
  }
}

bool PowerRestricted() { return SHRestricted(REST_NOCLOSE) != 0; }
bool CanHibernate() { return IsPwrHibernateAllowed() != FALSE; }

std::wstring UserName() {
  wchar_t name[256];
  ULONG size = ARRAYSIZE(name);
  if (GetUserNameExW(NameDisplay, name, &size) && *name) return name;
  DWORD n = ARRAYSIZE(name);
  return GetUserNameW(name, &n) ? name : L"User";
}

std::vector<PlaceItem> LoadPlaces(int iconPx, bool withIcons) {
  auto wic = withIcons ? create_instance<IWICImagingFactory>(CLSID_WICImagingFactory) : com_ptr<IWICImagingFactory>{};
  struct Spec { KNOWNFOLDERID const* id; wchar_t const *fallback, *target, *glyph; bool sep; };
  static const Spec kSpecs[] = {
      {&FOLDERID_Documents, L"Documents", L"shell:Personal", L"\xE8A5", false},
      {&FOLDERID_Downloads, L"Downloads", L"shell:Downloads", L"\xE896", false},
      {&FOLDERID_Pictures, L"Pictures", L"shell:My Pictures", L"\xE91B", false},
      {&FOLDERID_Music, L"Music", L"shell:My Music", L"\xEC4F", false},
      {&FOLDERID_Videos, L"Videos", L"shell:My Video", L"\xE714", false},
      {&FOLDERID_ComputerFolder, L"This PC", L"shell:MyComputerFolder", L"\xE977", true},
      {&FOLDERID_ControlPanelFolder, L"Control Panel", L"shell:ControlPanelFolder", L"\xE770", false},
      {nullptr, L"Run", L"shell:::{2559a1f3-21d7-11d4-bdaf-00c04f60b9f0}", L"\xE756", false},
  };
  std::vector<PlaceItem> out;
  for (auto const& s : kSpecs) {
    PlaceItem p{s.fallback, s.target, s.glyph, nullptr, s.sep};
    com_ptr<IShellItem> item;
    HRESULT hr = s.id ? SHGetKnownFolderItem(*s.id, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(item.put()))
                      : SHCreateItemFromParsingName(s.target, nullptr, IID_PPV_ARGS(item.put()));
    if (SUCCEEDED(hr) && item) {
      PWSTR name = nullptr;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && *name) p.name = name;
      CoTaskMemFree(name);
      if (wic) p.icon = IconOf(wic.get(), item.get(), iconPx);
    }
    out.push_back(std::move(p));
  }
  return out;
}

Bitmap UserPicture() {
  HANDLE token;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return nullptr;
  BYTE buf[256];
  DWORD len = 0;
  PWSTR sid = nullptr;
  bool ok = GetTokenInformation(token, TokenUser, buf, sizeof buf, &len) &&
            ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid, &sid);
  CloseHandle(token);
  if (!ok) return nullptr;
  std::wstring key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AccountPicture\\Users\\" + std::wstring(sid);
  LocalFree(sid);
  // Prefer small native account pictures (96/64/48 px) instead of decoding a 1080x1080 (4.6 MB) image for a 36 px circle.
  for (auto val : {L"Image96", L"Image64", L"Image48", L"Image192", L"Image208", L"Image240", L"Image448", L"Image1080", L"Image32"}) {
    wchar_t path[MAX_PATH];
    DWORD size = sizeof path;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), val, RRF_RT_REG_SZ, nullptr, path, &size) == ERROR_SUCCESS)
      if (auto bmp = LoadImageThumb(path, 96)) return bmp;
  }
  return nullptr;
}
