// Bloatless Raycast core for LiteStart Bar:
// System Commands, Quicklinks, Local Script Commands, Process Manager, and Async File Preview.
#include "litestart.h"
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

static std::string ToUtf8(std::wstring_view s) {
  if (s.empty()) return {};
  std::string out(WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr), '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), out.data(), int(out.size()), nullptr, nullptr);
  return out;
}

static std::wstring FromUtf8(std::string_view s) {
  if (s.empty()) return {};
  std::wstring out(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), int(out.size()));
  return out;
}

static std::wstring Trim(std::wstring_view s) {
  const size_t a = s.find_first_not_of(L" \t\r\n");
  if (a == s.npos) return {};
  const size_t b = s.find_last_not_of(L" \t\r\n");
  return std::wstring(s.substr(a, b - a + 1));
}

static std::wstring LowerStr(std::wstring_view s) {
  std::wstring out(s);
  CharLowerBuffW(out.data(), DWORD(out.size()));
  return out;
}

static std::wstring AppDataDir() {
  PWSTR p = nullptr;
  std::wstring dir;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) dir = std::wstring(p) + L"\\LiteStart";
  CoTaskMemFree(p);
  return dir;
}

std::wstring FormatSize(uint64_t bytes) {
  static constexpr wchar_t const* kUnits[] = {L"B", L"KB", L"MB", L"GB", L"TB"};
  double v = double(bytes);
  size_t u = 0;
  while (v >= 1024.0 && u + 1 < std::size(kUnits)) v /= 1024.0, ++u;
  if (u == 0) return std::format(L"{} B", bytes);
  if (v >= 100.0) return std::format(L"{:.0f} {}", v, kUnits[u]);
  if (v >= 10.0) return std::format(L"{:.1f} {}", v, kUnits[u]);
  return std::format(L"{:.2f} {}", v, kUnits[u]);
}

// ---- System Commands

std::vector<SysCmd> const& SystemCommands() {
  static const std::vector<SysCmd> cmds = {
      {L"search_files", L"Search Files", L"Search local files and folders with live preview", L"file finder browse folder documents", L"\xE8B7", true},
      {L"kill_process", L"Kill Process", L"Inspect and terminate running apps and processes", L"task manager quit end stop ram memory cpu", L"\xE711", true},
      {L"create_quicklink", L"Create Quicklink", L"Add a custom URL or folder shortcut with optional {query}", L"bookmark shortcut link add new url", L"\xE710", true},
      {L"manage_quicklinks", L"Manage Quicklinks", L"View, edit, or delete saved Quicklinks", L"bookmarks shortcuts links edit delete", L"\xE71B", true},
      {L"open_settings", L"LiteStart Settings", L"Configure layout, theme, motion, and search options", L"preferences config options theme appearance", L"\xE713", true},
      {L"toggle_theme", L"Toggle Dark / Light Mode", L"Switch Windows between Dark and Light appearance", L"dark mode light mode theme appearance color", L"\xE793", false},
      {L"empty_trash", L"Empty Recycle Bin", L"Permanently delete items in the Recycle Bin", L"trash bin garbage clear delete", L"\xE74D", false},
      {L"vol_mute", L"Mute / Unmute Volume", L"Toggle system audio mute", L"sound audio silence quiet speaker", L"\xE74F", false},
      {L"vol_up", L"Volume Up", L"Increase system volume by 10%", L"sound audio louder speaker", L"\xE995", false},
      {L"vol_down", L"Volume Down", L"Decrease system volume by 10%", L"sound audio quieter speaker", L"\xE993", false},
      {L"restart_explorer", L"Restart Explorer", L"Restart the Windows taskbar and shell", L"taskbar shell refresh explorer.exe", L"\xE72C", false},
      {L"open_scripts", L"Open Scripts Folder", L"Open your local Script Commands folder in Explorer", L"script commands folder bat ps1 py", L"\xE838", false},
      {L"reload_all", L"Reload Scripts & Quicklinks", L"Refresh local scripts and quicklinks immediately", L"refresh rescan scripts quicklinks", L"\xE777", false},
  };
  return cmds;
}

static bool AdjustVolume(int mode, std::wstring& msg) {  // 0 mute toggle, +1 up, -1 down
  winrt::com_ptr<IMMDeviceEnumerator> en;
  winrt::com_ptr<IMMDevice> dev;
  winrt::com_ptr<IAudioEndpointVolume> vol;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(en.put()))) ||
      FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, dev.put())) ||
      FAILED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, vol.put_void()))) {
    msg = L"No audio output device found";
    return false;
  }
  if (mode == 0) {
    BOOL muted = FALSE;
    if (FAILED(vol->GetMute(&muted))) return msg = L"Could not read mute state", false;
    vol->SetMute(!muted, nullptr);
    msg = !muted ? L"Audio muted" : L"Audio unmuted";
    return true;
  }
  float level = 0.f;
  if (FAILED(vol->GetMasterVolumeLevelScalar(&level))) return msg = L"Could not read volume", false;
  level = std::clamp(std::round((level + (mode > 0 ? .1f : -.1f)) * 20.f) / 20.f, 0.f, 1.f);
  vol->SetMute(FALSE, nullptr);
  vol->SetMasterVolumeLevelScalar(level, nullptr);
  msg = std::format(L"Volume: {}%", int(std::lround(level * 100.f)));
  return true;
}

static bool ToggleWindowsTheme(std::wstring& msg) {
  HKEY key{};
  if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, nullptr, 0,
                      KEY_READ | KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
    msg = L"Could not update theme registry";
    return false;
  }
  DWORD cur = 0, sz = sizeof cur;
  RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr, reinterpret_cast<BYTE*>(&cur), &sz);
  const DWORD next = cur ? 0u : 1u;
  RegSetValueExW(key, L"AppsUseLightTheme", 0, REG_DWORD, reinterpret_cast<BYTE const*>(&next), sizeof next);
  RegSetValueExW(key, L"SystemUsesLightTheme", 0, REG_DWORD, reinterpret_cast<BYTE const*>(&next), sizeof next);
  RegCloseKey(key);
  SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, LPARAM(L"ImmersiveColorSet"), SMTO_ABORTIFHUNG, 500, nullptr);
  msg = next ? L"Switched to Light Mode" : L"Switched to Dark Mode";
  return true;
}

static bool RestartExplorerShell(std::wstring& msg) {
  HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
  DWORD pid = 0;
  if (tray) GetWindowThreadProcessId(tray, &pid);
  if (pid) {
    if (HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid)) {
      TerminateProcess(h, 0);
      CloseHandle(h);
    }
  }
  Sleep(250);
  ShellExecuteW(nullptr, nullptr, L"explorer.exe", nullptr, nullptr, SW_SHOWNORMAL);
  msg = L"Explorer restarted";
  return true;
}

std::wstring RunSystemCommand(std::wstring const& id, bool* ok) {
  bool success = true;
  std::wstring msg;
  if (id == L"toggle_theme") {
    success = ToggleWindowsTheme(msg);
  } else if (id == L"empty_trash") {
    const HRESULT hr = SHEmptyRecycleBinW(nullptr, nullptr, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND);
    if (SUCCEEDED(hr)) msg = L"Recycle Bin emptied";
    else if (hr == E_UNEXPECTED) msg = L"Recycle Bin is already empty";
    else success = false, msg = L"Could not empty Recycle Bin";
  } else if (id == L"vol_mute") {
    success = AdjustVolume(0, msg);
  } else if (id == L"vol_up") {
    success = AdjustVolume(1, msg);
  } else if (id == L"vol_down") {
    success = AdjustVolume(-1, msg);
  } else if (id == L"restart_explorer") {
    success = RestartExplorerShell(msg);
  } else {
    success = false;
    msg = L"Unknown command";
  }
  if (ok) *ok = success;
  return msg;
}

// ---- Quicklinks

std::wstring QuicklinksFilePath() {
  const std::wstring dir = AppDataDir();
  return dir.empty() ? L"" : dir + L"\\quicklinks.json";
}

bool QuicklinkHasQuery(std::wstring_view link) {
  return link.find(L"{query}") != link.npos || link.find(L"{argument}") != link.npos;
}

std::wstring ExpandQuicklink(std::wstring const& link, std::wstring_view arg) {
  const bool url = link.starts_with(L"http://") || link.starts_with(L"https://");
  const std::wstring rep = url ? UrlEncodeText(arg) : std::wstring(arg);
  std::wstring out = link;
  for (std::wstring_view token : {std::wstring_view(L"{query}"), std::wstring_view(L"{argument}")}) {
    for (size_t at = 0; (at = out.find(token, at)) != out.npos;) {
      out.replace(at, token.size(), rep);
      at += rep.size();
    }
  }
  return out;
}

static std::vector<Quicklink> DefaultQuicklinks() {
  return {
      {L"ql_google", L"Search Google", L"https://www.google.com/search?q={query}", L"g"},
      {L"ql_github", L"Search GitHub", L"https://github.com/search?q={query}", L"gh"},
      {L"ql_youtube", L"Search YouTube", L"https://www.youtube.com/results?search_query={query}", L"yt"},
      {L"ql_wiki", L"Search Wikipedia", L"https://en.wikipedia.org/wiki/Special:Search?search={query}", L"w"},
  };
}

std::vector<Quicklink> LoadQuicklinks() {
  const std::wstring file = QuicklinksFilePath();
  if (file.empty()) return DefaultQuicklinks();
  if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
    auto defs = DefaultQuicklinks();
    SaveQuicklinks(defs);
    return defs;
  }
  std::ifstream in(file, std::ios::binary);
  if (!in) return {};
  try {
    const json j = json::parse(in);
    std::vector<Quicklink> out;
    auto const& arr = j.is_array() ? j : (j.contains("quicklinks") ? j.at("quicklinks") : json::array());
    int n = 0;
    for (auto const& it : arr) {
      if (!it.is_object()) continue;
      Quicklink q;
      q.name = FromUtf8(it.value("name", std::string()));
      q.link = FromUtf8(it.value("link", std::string()));
      q.alias = FromUtf8(it.value("alias", std::string()));
      q.id = FromUtf8(it.value("id", std::string()));
      if (q.id.empty()) q.id = L"ql_" + std::to_wstring(++n);
      if (!q.name.empty() && !q.link.empty()) out.push_back(std::move(q));
    }
    return out;
  } catch (...) {
    return {};
  }
}

void SaveQuicklinks(std::vector<Quicklink> const& links) {
  const std::wstring dir = AppDataDir();
  if (dir.empty()) return;
  CreateDirectoryW(dir.c_str(), nullptr);
  json arr = json::array();
  for (auto const& q : links) {
    json item{{"id", ToUtf8(q.id)}, {"name", ToUtf8(q.name)}, {"link", ToUtf8(q.link)}};
    if (!q.alias.empty()) item["alias"] = ToUtf8(q.alias);
    arr.push_back(std::move(item));
  }
  const std::wstring file = dir + L"\\quicklinks.json", tmp = file + L".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << arr.dump(2);
    if (!out.flush()) return;
  }
  MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

// ---- Script Commands

std::wstring ScriptsFolderPath(std::wstring const& customDir) {
  if (!customDir.empty()) return customDir;
  const std::wstring dir = AppDataDir();
  return dir.empty() ? L"" : dir + L"\\scripts";
}

void EnsureScriptsFolder(std::wstring const& customDir) {
  const std::wstring dir = ScriptsFolderPath(customDir);
  if (dir.empty()) return;
  CreateDirectoryW(AppDataDir().c_str(), nullptr);
  CreateDirectoryW(dir.c_str(), nullptr);
  const std::wstring readme = dir + L"\\README.txt";
  if (GetFileAttributesW(readme.c_str()) == INVALID_FILE_ATTRIBUTES) {
    std::ofstream out(readme, std::ios::binary | std::ios::trunc);
    out << "LiteStart Script Commands\r\n"
           "=========================\r\n"
           "Drop .bat, .cmd, .ps1, or .py files into this folder to run them from Bar.\r\n\r\n"
           "Optional header comments (first 20 lines, @litestart.* or @raycast.*):\r\n"
           "  # @litestart.title Flush DNS Cache\r\n"
           "  # @litestart.mode compact       (terminal | silent | compact | fullOutput)\r\n"
           "  # @litestart.description Clears the local DNS resolver cache\r\n"
           "  # @litestart.alias dns\r\n"
           "  # @litestart.argument1 Hostname\r\n";
  }
}

static ScriptCmd ParseScriptHeaders(std::wstring const& path, std::wstring const& stem, std::string_view content) {
  ScriptCmd cmd;
  cmd.id = L"script:" + LowerStr(path);
  cmd.title = stem;
  cmd.path = path;
  cmd.mode = ScriptMode::Terminal;

  std::istringstream ss{std::string(content)};
  std::string line;
  for (int i = 0; i < 20 && std::getline(ss, line); ++i) {
    std::wstring w = Trim(FromUtf8(line));
    if (w.empty()) continue;
    // Strip comment prefixes (#, ::, REM, //)
    if (w.starts_with(L"#")) w = Trim(w.substr(1));
    else if (w.starts_with(L"::")) w = Trim(w.substr(2));
    else if (w.starts_with(L"//")) w = Trim(w.substr(2));
    else if (w.size() >= 4 && LowerStr(w.substr(0, 4)) == L"rem ") w = Trim(w.substr(4));
    else continue;

    std::wstring_view tag;
    if (w.starts_with(L"@raycast.")) tag = std::wstring_view(w).substr(9);
    else if (w.starts_with(L"@litestart.")) tag = std::wstring_view(w).substr(11);
    else continue;

    const size_t sp = tag.find_first_of(L" \t:");
    if (sp == tag.npos) continue;
    const std::wstring key = LowerStr(tag.substr(0, sp));
    std::wstring val = Trim(tag.substr(sp + 1));
    if (val.empty()) continue;

    if (key == L"title") cmd.title = val;
    else if (key == L"description") cmd.desc = val;
    else if (key == L"alias") cmd.alias = val;
    else if (key == L"mode") {
      const std::wstring m = LowerStr(val);
      if (m == L"silent") cmd.mode = ScriptMode::Silent;
      else if (m == L"compact") cmd.mode = ScriptMode::Compact;
      else if (m == L"fulloutput" || m == L"full") cmd.mode = ScriptMode::FullOutput;
      else cmd.mode = ScriptMode::Terminal;
    } else if (key == L"argument1") {
      if (val.starts_with(L"{")) {
        try {
          const json j = json::parse(ToUtf8(val));
          cmd.argPlaceholder = FromUtf8(j.value("placeholder", std::string("Argument")));
        } catch (...) {
          cmd.argPlaceholder = L"Argument";
        }
      } else {
        cmd.argPlaceholder = val;
      }
    }
  }
  return cmd;
}

std::vector<ScriptCmd> LoadScripts(std::wstring const& customDir) {
  std::vector<ScriptCmd> out;
  const std::wstring dir = ScriptsFolderPath(customDir);
  if (dir.empty()) return out;
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
  if (h == INVALID_HANDLE_VALUE) return out;
  do {
    if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN)) continue;
    std::wstring name = fd.cFileName;
    const size_t dot = name.rfind(L'.');
    if (dot == name.npos || dot == 0) continue;
    const std::wstring ext = LowerStr(name.substr(dot));
    if (ext != L".bat" && ext != L".cmd" && ext != L".ps1" && ext != L".py") continue;
    const std::wstring full = dir + L"\\" + name;
    std::ifstream in(full, std::ios::binary);
    std::string head(4096, '\0');
    if (in) {
      in.read(head.data(), std::streamsize(head.size()));
      head.resize(size_t(in.gcount()));
    } else {
      head.clear();
    }
    out.push_back(ParseScriptHeaders(full, name.substr(0, dot), head));
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  std::sort(out.begin(), out.end(), [](ScriptCmd const& a, ScriptCmd const& b) {
    return CompareStringOrdinal(a.title.c_str(), -1, b.title.c_str(), -1, TRUE) == CSTR_LESS_THAN;
  });
  return out;
}

static std::wstring QuoteArg(std::wstring_view s) {
  std::wstring out = L"\"";
  size_t slashes = 0;
  for (wchar_t c : s) {
    if (c == L'"') out.append(slashes + 1, L'\\');
    slashes = c == L'\\' ? slashes + 1 : 0;
    out += c;
  }
  return out.append(slashes, L'\\') + L'"';
}

static std::wstring BuildScriptCommandLine(ScriptCmd const& cmd, std::wstring const& arg, bool keepOpen) {
  const size_t dot = cmd.path.rfind(L'.');
  const std::wstring ext = dot == cmd.path.npos ? L"" : LowerStr(cmd.path.substr(dot));
  const std::wstring qPath = QuoteArg(cmd.path);
  const std::wstring qArg = arg.empty() ? L"" : L" " + QuoteArg(arg);
  if (ext == L".ps1") {
    return std::wstring(L"powershell.exe ") + (keepOpen ? L"-NoExit " : L"") +
           L"-NoProfile -ExecutionPolicy Bypass -File " + qPath + qArg;
  }
  if (ext == L".py") {
    if (keepOpen) return L"cmd.exe /k python " + qPath + qArg;
    return L"python " + qPath + qArg;
  }
  // .bat / .cmd
  return std::wstring(keepOpen ? L"cmd.exe /k " : L"cmd.exe /c ") + L"\"" + qPath + qArg + L"\"";
}

void RunScriptAsync(ScriptCmd cmd, std::wstring arg, HWND hwnd, UINT doneMsg) {
  if (cmd.mode == ScriptMode::Terminal) {
    std::wstring cmdline = BuildScriptCommandLine(cmd, arg, true);
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    const size_t slash = cmd.path.find_last_of(L"\\/");
    const std::wstring cwd = slash == cmd.path.npos ? L"" : cmd.path.substr(0, slash);
    if (CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE, nullptr,
                       cwd.empty() ? nullptr : cwd.c_str(), &si, &pi)) {
      CloseHandle(pi.hThread);
      CloseHandle(pi.hProcess);
    }
    return;
  }
  std::thread([cmd = std::move(cmd), arg = std::move(arg), hwnd, doneMsg]() mutable {
    auto res = std::make_unique<ScriptRunResult>();
    res->title = cmd.title;
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rPipe = nullptr, wPipe = nullptr;
    if (!CreatePipe(&rPipe, &wPipe, &sa, 0)) {
      res->output = L"Could not create output pipe";
      if (PostMessageW(hwnd, doneMsg, 0, LPARAM(res.get()))) res.release();
      return;
    }
    SetHandleInformation(rPipe, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wPipe;
    si.hStdError = wPipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::wstring cmdline = BuildScriptCommandLine(cmd, arg, false);
    const size_t slash = cmd.path.find_last_of(L"\\/");
    const std::wstring cwd = slash == cmd.path.npos ? L"" : cmd.path.substr(0, slash);
    const BOOL started = CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                        cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    CloseHandle(wPipe);
    if (!started) {
      CloseHandle(rPipe);
      res->output = L"Could not launch script";
      if (PostMessageW(hwnd, doneMsg, 0, LPARAM(res.get()))) res.release();
      return;
    }
    std::string raw;
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(rPipe, buf, sizeof buf, &got, nullptr) && got > 0) {
      if (raw.size() < 65536) raw.append(buf, std::min<size_t>(got, 65536 - raw.size()));
    }
    CloseHandle(rPipe);
    WaitForSingleObject(pi.hProcess, 15000);
    GetExitCodeProcess(pi.hProcess, &res->exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    res->ok = res->exitCode == 0;
    res->output = FromUtf8(raw);
    // Extract last non-empty line for compact mode toast
    std::wistringstream wss(res->output);
    std::wstring ln;
    while (std::getline(wss, ln)) {
      ln = Trim(ln);
      if (!ln.empty()) res->compactLine = ln;
    }
    if (PostMessageW(hwnd, doneMsg, WPARAM(cmd.mode), LPARAM(res.get()))) res.release();
  }).detach();
}

// ---- Process Manager

std::vector<ProcInfo> LoadProcesses(int iconPx) {
  std::set<DWORD> windowed;
  EnumWindows([](HWND h, LPARAM lp) -> BOOL {
    if (!IsWindowVisible(h) || GetWindowTextLengthW(h) == 0) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid) reinterpret_cast<std::set<DWORD>*>(lp)->insert(pid);
    return TRUE;
  }, LPARAM(&windowed));

  std::vector<ProcInfo> out;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return out;
  const DWORD selfPid = GetCurrentProcessId();
  auto wic = winrt::try_create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  std::map<std::wstring, Bitmap> icons;

  PROCESSENTRY32W pe{sizeof pe};
  for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
    if (pe.th32ProcessID <= 4 || pe.th32ProcessID == selfPid) continue;
    ProcInfo info;
    info.pid = pe.th32ProcessID;
    info.name = pe.szExeFile;
    info.hasWindow = windowed.contains(info.pid);
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, info.pid);
    if (!h) h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, info.pid);
    if (h) {
      wchar_t path[MAX_PATH];
      DWORD sz = MAX_PATH;
      if (QueryFullProcessImageNameW(h, 0, path, &sz)) info.path = path;
      PROCESS_MEMORY_COUNTERS_EX2 pmc{sizeof pmc};
      if (GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof pmc))
        info.memBytes = pmc.PrivateWorkingSetSize ? pmc.PrivateWorkingSetSize : pmc.WorkingSetSize;
      else {
        PROCESS_MEMORY_COUNTERS pmc1{sizeof pmc1};
        if (GetProcessMemoryInfo(h, &pmc1, sizeof pmc1)) info.memBytes = pmc1.WorkingSetSize;
      }
      CloseHandle(h);
    }
    if (!info.path.empty() && wic) {
      const std::wstring key = LowerStr(info.path);
      if (auto it = icons.find(key); it != icons.end()) {
        info.icon = it->second;
      } else {
        winrt::com_ptr<IShellItem> item;
        if (SUCCEEDED(SHCreateItemFromParsingName(info.path.c_str(), nullptr, IID_PPV_ARGS(item.put()))))
          info.icon = icons[key] = IconOf(wic.get(), item.get(), iconPx);
      }
    }
    out.push_back(std::move(info));
  }
  CloseHandle(snap);
  std::sort(out.begin(), out.end(), [](ProcInfo const& a, ProcInfo const& b) {
    if (a.hasWindow != b.hasWindow) return a.hasWindow > b.hasWindow;
    if (a.memBytes != b.memBytes) return a.memBytes > b.memBytes;
    return CompareStringOrdinal(a.name.c_str(), -1, b.name.c_str(), -1, TRUE) == CSTR_LESS_THAN;
  });
  return out;
}

bool KillProcessByPid(DWORD pid, std::wstring* err) {
  if (pid <= 4 || pid == GetCurrentProcessId()) {
    if (err) *err = L"Protected process";
    return false;
  }
  HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
  if (!h) {
    if (err) *err = L"Access denied (try elevated)";
    return false;
  }
  const BOOL ok = TerminateProcess(h, 1);
  CloseHandle(h);
  if (!ok && err) *err = L"Failed to terminate process";
  return ok != FALSE;
}

// ---- Async File Preview & Metadata

static bool HasExt(std::wstring_view path, wchar_t const* list) {
  const size_t dot = path.rfind(L'.'), slash = path.find_last_of(L"\\/");
  if (dot == path.npos || (slash != path.npos && dot < slash)) return false;
  const std::wstring ext = L" " + LowerStr(path.substr(dot)) + L" ";
  return wcsstr(list, ext.c_str()) != nullptr;
}

static std::wstring ReadTextSnippet(std::wstring const& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return {};
  std::string raw(2048, '\0');
  in.read(raw.data(), std::streamsize(raw.size()));
  raw.resize(size_t(in.gcount()));
  if (raw.empty()) return L"(Empty file)";
  std::wstring text;
  if (raw.size() >= 2 && uint8_t(raw[0]) == 0xFF && uint8_t(raw[1]) == 0xFE) {
    text.assign(reinterpret_cast<wchar_t const*>(raw.data() + 2), (raw.size() - 2) / 2);
  } else {
    size_t off = (raw.size() >= 3 && uint8_t(raw[0]) == 0xEF && uint8_t(raw[1]) == 0xBB && uint8_t(raw[2]) == 0xBF) ? 3 : 0;
    for (size_t i = off; i < raw.size(); ++i)
      if (raw[i] == '\0') return L"(Binary file)";
    text = FromUtf8(std::string_view(raw).substr(off));
  }
  // Normalize CRLF and cap to ~18 lines
  std::wstring out;
  int lines = 0;
  for (wchar_t c : text) {
    if (c == L'\r') continue;
    if (c == L'\t') out += L"  ";
    else out += c;
    if (c == L'\n' && ++lines >= 18) break;
  }
  return out;
}

static std::wstring FormatDate(FILETIME ft) {
  FILETIME local{};
  SYSTEMTIME st{};
  if (!FileTimeToLocalFileTime(&ft, &local) || !FileTimeToSystemTime(&local, &st)) return Ago(ft);
  wchar_t date[64]{}, time[32]{};
  GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, nullptr, date, ARRAYSIZE(date), nullptr);
  GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, time, ARRAYSIZE(time));
  return std::wstring(date) + L" " + time + L" (" + Ago(ft) + L")";
}

static struct {
  std::mutex lock;
  std::condition_variable wake;
  std::wstring path;
  HWND hwnd{};
  UINT msg{};
  unsigned gen{};
  int px{};
  bool pending = false, started = false;
} s_prev;

void RequestFilePreview(HWND hwnd, UINT msg, std::wstring path, unsigned gen, int iconPx) {
  {
    std::lock_guard l(s_prev.lock);
    if (path.empty() && !s_prev.started) return;
    s_prev.path = std::move(path);
    s_prev.hwnd = hwnd;
    s_prev.msg = msg;
    s_prev.gen = gen;
    s_prev.px = iconPx;
    s_prev.pending = true;
    if (s_prev.started) {
      s_prev.wake.notify_one();
      return;
    }
    s_prev.started = true;
  }
  std::thread([] {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    auto wic = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    for (;;) {
      std::wstring path;
      HWND hwnd;
      UINT msg;
      unsigned gen;
      int px;
      {
        std::unique_lock l(s_prev.lock);
        s_prev.wake.wait(l, [] { return s_prev.pending; });
        s_prev.pending = false;
        path = s_prev.path, hwnd = s_prev.hwnd, msg = s_prev.msg, gen = s_prev.gen, px = s_prev.px;
      }
      if (path.empty()) continue;
      auto p = std::make_unique<FilePreview>();
      p->path = path;
      const size_t slash = path.find_last_of(L"\\/");
      p->name = slash == path.npos ? path : path.substr(slash + 1);
      p->folder = slash == path.npos ? L"" : path.substr(0, slash);
      p->type = FileTypeOf(path);

      WIN32_FILE_ATTRIBUTE_DATA fad{};
      if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        p->isDir = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        const uint64_t bytes = (uint64_t(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        p->sizeText = p->isDir ? L"Folder" : FormatSize(bytes);
        p->modifiedText = FormatDate(fad.ftLastWriteTime);
      }
      if (!p->isDir) {
        if (HasExt(path, L" .png .jpg .jpeg .gif .bmp .webp .ico .tif .tiff ")) {
          p->isImage = true;
          p->thumb = LoadImageThumb(path, 360);
        } else if (HasExt(path, L" .txt .md .json .ini .cfg .log .csv .xml .yml .yaml .toml .c .cpp .h .hpp .cs .py .js .ts .tsx .jsx .html .css .rs .go .java .lua .sh .bat .cmd .ps1 .sql .iss .cmake ")) {
          p->isText = true;
          p->textSnippet = ReadTextSnippet(path);
        }
      }
      winrt::com_ptr<IShellItem> item;
      if (wic && SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(item.put()))))
        p->icon = IconOf(wic.get(), item.get(), std::max(px, 64));

      bool superseded = false;
      {
        std::lock_guard l(s_prev.lock);
        superseded = s_prev.pending;
      }
      if (!superseded && PostMessageW(hwnd, msg, gen, LPARAM(p.get()))) p.release();
    }
  }).detach();
}

// ---- File Helpers

bool MoveToRecycleBin(std::wstring const& path) {
  std::wstring dbl = path;
  dbl.push_back(L'\0');
  dbl.push_back(L'\0');
  SHFILEOPSTRUCTW op{};
  op.wFunc = FO_DELETE;
  op.pFrom = dbl.c_str();
  op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
  return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}

void OpenInTerminal(std::wstring const& path) {
  const DWORD attr = GetFileAttributesW(path.c_str());
  std::wstring dir = path;
  if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
    const size_t slash = path.find_last_of(L"\\/");
    if (slash != path.npos) dir = path.substr(0, slash);
  }
  wchar_t found[MAX_PATH];
  if (SearchPathW(nullptr, L"wt.exe", nullptr, MAX_PATH, found, nullptr)) {
    const std::wstring args = L"-d " + QuoteArg(dir);
    ShellExecuteW(nullptr, nullptr, found, args.c_str(), dir.c_str(), SW_SHOWNORMAL);
    return;
  }
  ShellExecuteW(nullptr, nullptr, L"powershell.exe", nullptr, dir.c_str(), SW_SHOWNORMAL);
}

// ---- Self-check

int RaycastSelfCheck() {
  int failed = 0;
  auto check = [&](bool ok) {
    if (!ok) ++failed, LOG(L"raycast self-check failed");
  };
  check(!SystemCommands().empty());
  check(QuicklinkHasQuery(L"https://github.com/search?q={query}"));
  check(!QuicklinkHasQuery(L"C:\\Users\\neon\\Documents"));
  check(ExpandQuicklink(L"https://github.com/search?q={query}", L"c++ d2d") == L"https://github.com/search?q=c%2B%2B%20d2d");
  check(ExpandQuicklink(L"C:\\Projects\\{query}", L"LiteShell") == L"C:\\Projects\\LiteShell");
  check(FormatSize(512) == L"512 B" && FormatSize(1536) == L"1.50 KB" && FormatSize(5 * 1024 * 1024) == L"5.00 MB");
  const auto sc = ParseScriptHeaders(L"C:\\scripts\\flush.ps1", L"flush",
                                     "# @raycast.title Flush DNS\n"
                                     "# @raycast.mode compact\n"
                                     "# @litestart.alias dns\n"
                                     "# @raycast.description Clear DNS cache\n"
                                     "# @raycast.argument1 {\"type\":\"text\",\"placeholder\":\"Host\"}\n");
  check(sc.title == L"Flush DNS" && sc.mode == ScriptMode::Compact && sc.alias == L"dns" && sc.desc == L"Clear DNS cache" && sc.argPlaceholder == L"Host");
  return failed;
}
