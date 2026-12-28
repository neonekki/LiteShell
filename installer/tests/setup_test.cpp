// Console test for what an install or an update depends on: versions, checksums, defaults.ini, the helper's steps.
// installer\build.cmd builds and runs it. It touches %TEMP% and HKCU\Software\LiteShellSetupTest, and removes both.
#include <winrt/base.h>
#define wWinMain HelperMain
#include "../helper.cpp"
#include "../../hub/Updater.h"
#include "../../libs/litelib/ini_values.h"

static int g_failed;
#define CHECK(x) do { if (!(x)) { g_failed++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static void Versions()
{
    const wchar_t* order[] = { L"0.9.9", L"0.10.3", L"0.11.1", L"1.0.0-alpha", L"1.0.0-alpha.1", L"1.0.0-beta", L"1.0.0-beta.1",
        L"1.0.0-beta.2", L"1.0.0-beta.10", L"1.0.0-rc.1", L"1.0.0", L"1.0.1-beta.1", L"1.0.1", L"1.10.0", L"2.0.0" };
    for (int i = 0; i < ARRAYSIZE(order); i++)
        for (int j = 0; j < ARRAYSIZE(order); j++) {
            const int c = CompareVersions(order[i], order[j]);
            CHECK((c > 0) - (c < 0) == (i > j) - (i < j));
        }
    CHECK(!CompareVersions(L"v1.0.0-beta.1", L"1.0.0-beta.1"));
    CHECK(!CompareVersions(L"1.0", L"1.0.0"));
    CHECK(!CompareVersions(L"1.0.0+abc", L"1.0.0"));
}

static void Checksums()
{
    const std::wstring a(64, L'a'), b(64, L'b');
    const std::wstring sums = a + L"  LiteShellSetup.exe\r\n" + b + L" *NeonToolsSetup.exe\n";
    CHECK(ListedHash(sums, L"LiteShellSetup.exe") == a);
    CHECK(ListedHash(sums, L"NeonToolsSetup.exe") == b);
    CHECK(ListedHash(sums, L"Setup.exe").empty());
    CHECK(ListedHash(a + L"  LiteShellSetup.exe", L"LiteShellSetup.exe") == a);
    CHECK(ListedHash(L"abc  LiteShellSetup.exe\n", L"LiteShellSetup.exe").empty());
    CHECK(ListedHash(L"", L"LiteShellSetup.exe").empty());
}

// defaults.ini the way setup writes it, read the way Lited reads it.
static void Defaults(const std::wstring& dir)
{
    const std::wstring path = dir + L"\\defaults.ini";
    WritePrivateProfileStringW(L"apps", L"litestart", L"true", path.c_str());
    WritePrivateProfileStringW(L"apps", L"litebar", L"false", path.c_str());
    IniDoc d;
    IniInit(&d);
    CHECK(IniLoadFile(&d, path.c_str()) == INI_OK);
    bool on = false, off = true, missing = true;
    CHECK(IniGetBool(&d, L"apps", L"litestart", &on) && on);
    CHECK(IniGetBool(&d, L"apps", L"litebar", &off) && !off);
    CHECK(!IniGetBool(&d, L"apps", L"litesnip", &missing) && missing);
    CHECK(IniLoadText(&d, L"[apps]\nlitestart=1\nlitebar=off\nlitesnip=maybe\n"));
    CHECK(IniGetBool(&d, L"apps", L"litestart", &on) && on);
    CHECK(IniGetBool(&d, L"apps", L"litebar", &off) && !off);
    CHECK(!IniGetBool(&d, L"apps", L"litesnip", &missing));
    IniFree(&d);
}

static void OnlyOurs()
{
    const std::wstring dir = L"D:\\Tools";
    CHECK(IsOurs(L"D:\\Tools\\LiteShell.exe", dir));
    CHECK(IsOurs(L"d:\\tools\\litesnip\\liteshell.exe", dir));
    CHECK(!IsOurs(L"D:\\Tools\\Other.exe", dir));
    CHECK(!IsOurs(L"D:\\Tools\\Other\\LiteShell.exe", dir));
    CHECK(!IsOurs(L"D:\\ToolsLiteShell.exe", dir));
}

// This program plays NeonTools' uninstaller: "gone" removes its key and ends, "stays" does not, "fails" ends with 1,
// "hangs" does not end in time.
static const wchar_t kTestKey[] = L"Software\\LiteShellSetupTest";
static int FakeUninstaller(const wchar_t* how)
{
    if (!wcsstr(GetCommandLineW(), L" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART") || !wcscmp(how, L"fails")) return 1;
    if (!wcscmp(how, L"hangs")) Sleep(3000);
    if (!wcscmp(how, L"gone")) Sleep(300), RegDeleteKeyW(HKEY_CURRENT_USER, kTestKey);
    return 0;
}

static bool Try(const wchar_t* how)
{
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const std::wstring cmd = L"\"" + std::wstring(exe) + L"\" " + how;
    RegSetKeyValueW(HKEY_CURRENT_USER, kTestKey, L"UninstallString", REG_SZ, cmd.c_str(), DWORD((cmd.size() + 1) * sizeof(wchar_t)));
    return Uninstall(HKEY_CURRENT_USER, kTestKey, 1500);
}

static void Migration()
{
    RegDeleteKeyW(HKEY_CURRENT_USER, kTestKey);
    CHECK(Uninstall(HKEY_CURRENT_USER, kTestKey, 1500));   // there is no NeonTools
    CHECK(Try(L"gone"));
    CHECK(!Try(L"stays"));
    CHECK(!Try(L"fails"));
    CHECK(!Try(L"hangs"));
    RegDeleteKeyW(HKEY_CURRENT_USER, kTestKey);
}

int wmain(int argc, wchar_t** argv)
{
    if (argc > 1) return FakeUninstaller(argv[1]);
    wchar_t dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    wcscat_s(dir, L"LiteShellSetupTest");
    CreateDirectoryW(dir, nullptr);
    Versions();
    Checksums();
    Defaults(dir);
    OnlyOurs();
    Migration();
    DeleteFileW((std::wstring(dir) + L"\\defaults.ini").c_str());
    RemoveDirectoryW(dir);
    if (g_failed) printf("%d checks failed\n", g_failed);
    else printf("SETUP_TEST_OK\n");
    return g_failed;
}
