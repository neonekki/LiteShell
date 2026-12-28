// System commands, the process list and the file preview.
#include "litestart.h"
#include "appearance.h"
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <psapi.h>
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

static std::wstring FromUtf8(std::string_view s) {
  if (s.empty()) return {};
  std::wstring out(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), int(out.size()));
  return out;
}

static std::wstring LowerStr(std::wstring_view s) {
  std::wstring out(s);
  CharLowerBuffW(out.data(), DWORD(out.size()));
  return out;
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

// ---- system commands

std::vector<SysCmd> const& SystemCommands() {
  static const std::vector<SysCmd> cmds = {
      {L"search_files", L"Find files", L"Files and folders, with a preview", L"search browse documents folder", L"\xE8B7", true},
      {L"kill_process", L"End process", L"Stops a program that hangs or runs in the background", L"kill quit stop task manager memory cpu", L"\xE711", true, true},
      {L"open_settings", L"Start settings", L"Opens LiteShell Hub", L"preferences options litestart liteshell", L"\xE713", true},
      {L"toggle_theme", L"Switch between light and dark", L"Changes Windows' colors", L"dark mode light mode theme", L"\xE793"},
      {L"empty_trash", L"Empty Recycle Bin", L"Deletes what is in it for good", L"trash bin clear delete", L"\xE74D", false, true},
      {L"vol_mute", L"Mute or unmute", L"Turns the sound off or on", L"sound volume silent speaker", L"\xE74F"},
      {L"vol_up", L"Volume up", L"10% louder", L"sound louder speaker", L"\xE995"},
      {L"vol_down", L"Volume down", L"10% quieter", L"sound quieter speaker", L"\xE993"},
      {L"restart_explorer", L"Restart Explorer", L"Restarts the taskbar and closes folder windows", L"shell explorer.exe", L"\xE72C"},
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
    msg = L"No speakers or headphones are connected";
    return false;
  }
  if (mode == 0) {
    BOOL muted = FALSE;
    if (FAILED(vol->GetMute(&muted))) return msg = L"Could not change the volume", false;
    vol->SetMute(!muted, nullptr);
    msg = !muted ? L"Sound off" : L"Sound on";
    return true;
  }
  float level = 0.f;
  if (FAILED(vol->GetMasterVolumeLevelScalar(&level))) return msg = L"Could not change the volume", false;
  level = std::clamp(std::round((level + (mode > 0 ? .1f : -.1f)) * 20.f) / 20.f, 0.f, 1.f);
  vol->SetMute(FALSE, nullptr);
  vol->SetMasterVolumeLevelScalar(level, nullptr);
  msg = std::format(L"Volume {}%", int(std::lround(level * 100.f)));
  return true;
}

static bool ToggleWindowsTheme(std::wstring& msg) {
  HKEY key{};
  if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, nullptr, 0,
                      KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
    msg = L"Could not change Windows' colors";
    return false;
  }
  const DWORD next = LiteWindowsLight(LITE_MODE_APP) ? 0 : 1;
  RegSetValueExW(key, L"AppsUseLightTheme", 0, REG_DWORD, reinterpret_cast<BYTE const*>(&next), sizeof next);
  RegSetValueExW(key, L"SystemUsesLightTheme", 0, REG_DWORD, reinterpret_cast<BYTE const*>(&next), sizeof next);
  RegCloseKey(key);
  SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, LPARAM(L"ImmersiveColorSet"), SMTO_ABORTIFHUNG, 500, nullptr);
  msg = next ? L"Light mode is on" : L"Dark mode is on";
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
  msg = L"Explorer was restarted";
  return true;
}

std::wstring RunSystemCommand(std::wstring const& id, bool* ok) {
  bool success = true;
  std::wstring msg;
  if (id == L"toggle_theme") {
    success = ToggleWindowsTheme(msg);
  } else if (id == L"empty_trash") {
    const HRESULT hr = SHEmptyRecycleBinW(nullptr, nullptr, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND);
    if (SUCCEEDED(hr)) msg = L"The Recycle Bin is empty now";
    else if (hr == E_UNEXPECTED) msg = L"The Recycle Bin was already empty";
    else success = false, msg = L"Could not empty the Recycle Bin";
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
  *ok = success;
  return msg;
}

// ---- processes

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

std::vector<Result> SearchProcesses(std::vector<ProcInfo> const& procs, std::wstring_view query) {
  std::vector<Result> out;
  for (const bool window : {true, false}) {
    const size_t first = out.size();
    for (auto const& p : procs) {
      size_t at = 0;
      const int m = query.empty() ? 0 : MatchQuery(p.name, query, &at);
      const std::wstring pid = std::to_wstring(p.pid);
      if (p.hasWindow != window || (m < 0 && !pid.starts_with(query))) continue;
      if (out.size() == first) out.push_back({Kind::Section, window ? L"Apps" : L"Background processes"});
      Result r{Kind::Process, p.name, L"Process " + pid, pid, p.icon, at, m == 0 || m == 1 ? query.size() : 0};
      r.badge = p.memBytes ? FormatSize(p.memBytes) : L"";
      r.confirm = true;
      out.push_back(std::move(r));
    }
  }
  return out;
}

DWORD KillProcessByPid(DWORD pid) {
  if (pid <= 4 || pid == GetCurrentProcessId()) return ERROR_ACCESS_DENIED;
  const HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
  if (!h) return GetLastError();
  const DWORD error = TerminateProcess(h, 1) ? 0 : GetLastError();
  CloseHandle(h);
  return error;
}

// ---- file preview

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
  if (raw.empty()) return L"This file is empty";
  std::wstring text;
  if (raw.size() >= 2 && uint8_t(raw[0]) == 0xFF && uint8_t(raw[1]) == 0xFE) {
    text.assign(reinterpret_cast<wchar_t const*>(raw.data() + 2), (raw.size() - 2) / 2);
  } else {
    size_t off = (raw.size() >= 3 && uint8_t(raw[0]) == 0xEF && uint8_t(raw[1]) == 0xBB && uint8_t(raw[2]) == 0xBF) ? 3 : 0;
    for (size_t i = off; i < raw.size(); ++i)
      if (raw[i] == '\0') return {};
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
      if (!p->isDir && !(fad.dwFileAttributes & FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) {  // that one is in the cloud: reading it would download it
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
