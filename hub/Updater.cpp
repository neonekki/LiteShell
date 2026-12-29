#include <windows.h>
#include <bcrypt.h>
#include <objbase.h>
#include <shellapi.h>
#include <filesystem>
#include "Updater.h"
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Web.Http.h>
#include <winrt/Windows.Web.Http.Headers.h>
#include "../installer/version.h"

#pragma comment(lib, "bcrypt.lib")

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Web::Http;
namespace json = winrt::Windows::Data::Json;
namespace streams = winrt::Windows::Storage::Streams;

static const wchar_t kReleases[] = L"https://api.github.com/repos/neonekki/LiteShell/releases?per_page=10";
static const wchar_t kSetup[] = L"LiteShellSetup.exe";
static const wchar_t kFolder[] = L"LiteShellUpdate-";   // in %TEMP%, a new one for each download

// The setup that was checked. Open until the Hub ends, so no other program can change it before it runs.
static file_handle s_setup;

// ---- versions and checksums ----

static std::wstring_view TakePart(std::wstring_view& v)
{
    const size_t dot = v.find(L'.');
    const auto part = v.substr(0, dot);
    v = dot == v.npos ? std::wstring_view{} : v.substr(dot + 1);
    return part;
}

static int CompareParts(std::wstring_view a, std::wstring_view b)
{
    auto number = [](std::wstring_view p) { return p.find_first_not_of(L"0123456789") == p.npos; };
    if (number(a) != number(b)) return number(a) ? -1 : 1;
    if (number(a) && a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    return a.compare(b);
}

int CompareVersions(std::wstring_view a, std::wstring_view b)
{
    auto takeSuffix = [](std::wstring_view& v) {
        if (v.starts_with(L'v')) v.remove_prefix(1);
        v = v.substr(0, v.find(L'+'));
        const size_t dash = v.find(L'-');
        const auto suffix = dash == v.npos ? std::wstring_view{} : v.substr(dash + 1);
        v = v.substr(0, dash);
        return suffix;
    };
    auto sa = takeSuffix(a), sb = takeSuffix(b);
    while (!a.empty() || !b.empty()) {
        const auto pa = TakePart(a), pb = TakePart(b);
        if (int c = CompareParts(pa.empty() ? L"0" : pa, pb.empty() ? L"0" : pb)) return c;
    }
    if (sa.empty() || sb.empty()) return int(sa.empty()) - int(sb.empty());   // the finished version is above its betas
    while (!sa.empty() && !sb.empty())
        if (int c = CompareParts(TakePart(sa), TakePart(sb))) return c;
    return int(!sa.empty()) - int(!sb.empty());
}

std::wstring ListedHash(std::wstring_view sums, std::wstring_view name)
{
    while (!sums.empty()) {
        const size_t end = sums.find(L'\n');
        auto line = sums.substr(0, end);
        sums = end == sums.npos ? std::wstring_view{} : sums.substr(end + 1);
        if (line.ends_with(L'\r')) line.remove_suffix(1);
        // 64 digits, a space, then a space or a star (sha256sum's text and binary mode), then the name
        if (line.size() > 66 && line[64] == L' ' && line.substr(66) == name) return std::wstring(line.substr(0, 64));
    }
    return L"";
}

static std::wstring FileHash(HANDLE file)
{
    LARGE_INTEGER size{};
    BYTE sha[32]{};
    check_bool(GetFileSizeEx(file, &size));
    const handle map{ check_pointer(CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr)) };
    void* view = check_pointer(MapViewOfFile(map.get(), FILE_MAP_READ, 0, 0, 0));
    const NTSTATUS status = BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, static_cast<PUCHAR>(view), ULONG(size.QuadPart), sha, sizeof sha);
    UnmapViewOfFile(view);
    check_nt(status);
    std::wstring hex;
    for (BYTE b : sha) hex += { L"0123456789abcdef"[b >> 4], L"0123456789abcdef"[b & 15] };
    return hex;
}

// ---- GitHub ----

static HttpClient GitHub()
{
    HttpClient client;
    client.DefaultRequestHeaders().UserAgent().ParseAdd(L"LiteShellHub/" LITESHELL_VERSION_STR);   // GitHub refuses requests without one
    return client;
}

// For a catch block: the errors of GitHub and the network in words for the user, any other as it is.
[[noreturn]] static void Rethrow(hresult hr)
{
    const int code = HRESULT_CODE(hr);
    if (HRESULT_FACILITY(hr) == FACILITY_HTTP)
        throw hresult_error(hr, code == 403 || code == 429 ? L"There were too many update checks from your network. Try again in an hour."
                                                           : L"GitHub answered with error " + to_hstring(code) + L". Try again later.");
    if (HRESULT_FACILITY(hr) == FACILITY_WIN32 && code / 1000 == 12)   // WinINet's errors
        throw hresult_error(hr, L"GitHub could not be reached. Check your internet connection.");
    throw;
}

IAsyncAction FindUpdate(std::shared_ptr<Update> result, std::shared_ptr<std::wstring> etag)
{
    (co_await get_cancellation_token()).enable_propagation();
    co_await resume_background();

    // What the last update left behind. A setup that still runs keeps its folder.
    const std::filesystem::path temp = std::filesystem::temp_directory_path();
    WIN32_FIND_DATAW found;
    HANDLE find = FindFirstFileW((temp / kFolder).concat(L"*").c_str(), &found);
    if (find != INVALID_HANDLE_VALUE) {
        std::error_code ignored;
        do std::filesystem::remove_all(temp / found.cFileName, ignored);
        while (FindNextFileW(find, &found));
        FindClose(find);
    }

    try {
        const HttpClient client = GitHub();
        HttpRequestMessage req(HttpMethod::Get(), Uri{ kReleases });
        if (etag && !etag->empty()) req.Headers().TryAppendWithoutValidation(L"If-None-Match", *etag);
        const auto response = co_await client.SendRequestAsync(req);
        *result = {};
        if (response.StatusCode() == HttpStatusCode::NotModified) co_return;
        response.EnsureSuccessStatusCode();
        if (etag) {
            if (auto tag = response.Headers().TryLookup(L"ETag")) *etag = tag->c_str();
        }
        const auto body = co_await response.Content().ReadAsStringAsync();
        const auto releases = json::JsonArray::Parse(body);
        std::wstring top = L"" LITESHELL_VERSION_STR;
        for (auto const& r : releases) {
            const auto release = r.GetObject();
            std::wstring tag{ release.GetNamedString(L"tag_name") };
            if (tag.starts_with(L'v')) tag.erase(0, 1);
            if (tag.empty() || !iswdigit(tag[0]) || CompareVersions(tag, top) <= 0) continue;
            Update u{ tag };
            for (auto const& a : release.GetNamedArray(L"assets")) {
                const auto asset = a.GetObject();
                const auto name = asset.GetNamedString(L"name"), url = asset.GetNamedString(L"browser_download_url");
                if (name == kSetup) u.setupUrl = url, u.size = uint64_t(asset.GetNamedNumber(L"size"));
                if (name == L"SHA256SUMS.txt") u.sumsUrl = url;
            }
            if (u.setupUrl.empty() || u.sumsUrl.empty()) continue;   // still being uploaded
            const auto notes = release.GetNamedValue(L"body", nullptr);
            if (notes && notes.ValueType() == json::JsonValueType::String) u.notes = notes.GetString();
            top = tag;
            *result = std::move(u);
        }
    } catch (hresult_error const& e) {
        Rethrow(e.code());
    }
}

static IAsyncAction Download(HttpClient client, Update update, std::wstring path, std::function<void(double)> progress)
{
    (co_await get_cancellation_token()).enable_propagation();
    const auto response = co_await client.GetAsync(Uri{ update.setupUrl }, HttpCompletionOption::ResponseHeadersRead);
    const auto body = co_await response.EnsureSuccessStatusCode().Content().ReadAsInputStreamAsync();
    const file_handle file{ CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr) };
    check_bool(bool(file));
    const streams::Buffer buffer(64 * 1024);
    for (uint64_t done = 0;;) {
        const auto part = co_await body.ReadAsync(buffer, buffer.Capacity(), streams::InputStreamOptions::None);
        if (!part.Length()) break;
        DWORD wrote;
        check_bool(WriteFile(file.get(), part.data(), part.Length(), &wrote, nullptr));
        done += part.Length();
        if (update.size) progress((std::min)(1.0, double(done) / double(update.size)));
    }
}

IAsyncAction InstallUpdate(Update update, std::function<void(double)> progress)
{
    (co_await get_cancellation_token()).enable_propagation();
    const HWND owner = GetActiveWindow();   // Windows shows its admin question over it
    const std::wstring folder = std::filesystem::temp_directory_path() / std::wstring(kFolder + to_hstring(GuidHelper::CreateNewGuid()));
    const std::wstring path = folder + L"\\" + kSetup;
    check_bool(CreateDirectoryW(folder.c_str(), nullptr));

    std::wstring listed;
    try {
        const HttpClient client = GitHub();
        listed = ListedHash(co_await client.GetStringAsync(Uri{ update.sumsUrl }), kSetup);
        co_await Download(client, update, path, progress);
    } catch (hresult_error const& e) {
        Rethrow(e.code());
    }

    // Nobody can write to the file from here on, so what is checked is what runs.
    co_await resume_background();
    s_setup.attach(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    check_bool(bool(s_setup));
    if (listed.empty() || _wcsicmp(FileHash(s_setup.get()).c_str(), listed.c_str()))
        throw hresult_error(TRUST_E_BAD_DIGEST, L"The download is damaged, so nothing was installed. Try again.");

    // No /SUPPRESSMSGBOXES: when setup fails, the user reads why.
    SHELLEXECUTEINFOW sei{ sizeof sei };
    sei.fMask = SEE_MASK_NOASYNC;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = path.c_str();
    sei.lpParameters = L"/SILENT /NORESTART /update";
    sei.nShow = SW_SHOWNORMAL;
    const HRESULT sta = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);   // what ShellExecuteEx asks for
    const DWORD error = ShellExecuteExW(&sei) ? 0 : GetLastError();
    if (SUCCEEDED(sta)) CoUninitialize();
    if (error == ERROR_CANCELLED) throw hresult_error(HRESULT_FROM_WIN32(error), L"The update needs admin rights, so nothing was installed.");
    check_win32(error);
}
