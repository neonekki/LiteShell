#include "common/notify.h"
#include <roapi.h>
#include <winstring.h>
#include <shlwapi.h>
#include <windows.data.xml.dom.h>
#include <windows.ui.notifications.h>
#include "appid.h"
#include "common/log.h"

using namespace ABI::Windows::Data::Xml::Dom;
using namespace ABI::Windows::UI::Notifications;

namespace {

template <class T> struct Ref {
    T* p = nullptr;
    ~Ref() { if (p) p->Release(); }
    T* operator->() const { return p; }
    void** Out() { return (void**)&p; }
};

struct String {   // a WinRT string that borrows s
    HSTRING_HEADER header;
    HSTRING h = nullptr;
    explicit String(const wchar_t* s) { WindowsCreateStringReference(s, (UINT32)lstrlenW(s), &header, &h); }
};

struct Xml {
    wchar_t s[8192];
    int len = 0;
    bool full = false;
    void Add(const wchar_t* t, int n)
    {
        if (len + n >= ARRAYSIZE(s)) {
            full = true;
            return;
        }
        CopyMemory(s + len, t, n * sizeof(wchar_t));
        s[len += n] = 0;
    }
    void Raw(const wchar_t* t) { Add(t, lstrlenW(t)); }
    void Text(const wchar_t* t)
    {
        for (; *t; t++)
            if (*t == L'&') Raw(L"&amp;");
            else if (*t == L'<') Raw(L"&lt;");
            else if (*t == L'"') Raw(L"&quot;");
            else if (*t >= L' ') Add(t, 1);
    }
    // path as file:///C:/..., without its last part when folder is set
    void Url(const wchar_t* path, bool folder)
    {
        wchar_t p[MAX_PATH], url[2084];
        DWORD cch = ARRAYSIZE(url);
        lstrcpynW(p, path, MAX_PATH);
        if (folder) PathRemoveFileSpecW(p);
        if (SUCCEEDED(UrlCreateFromPathW(p, url, &cch, 0))) Text(url);
    }
};

// Windows takes the name and the icon of a program without a package from here.
void RegisterApp()
{
    const wchar_t key[] = L"Software\\Classes\\AppUserModelId\\" LITESHELL_APP_ID;
    wchar_t existing[MAX_PATH] = {};
    DWORD sz = sizeof existing;
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"IconUri", RRF_RT_REG_SZ, nullptr, existing, &sz) == ERROR_SUCCESS &&
        existing[0] && PathFileExistsW(existing))
        return;
    RegSetKeyValueW(HKEY_CURRENT_USER, key, L"DisplayName", REG_SZ, L"LiteShell", sizeof(L"LiteShell"));
    wchar_t icon[MAX_PATH + 16];
    GetModuleFileNameW(nullptr, icon, MAX_PATH);
    PathRemoveFileSpecW(icon);   // the install folder, or an app's folder in it
    for (int i = 0; i < 2; i++, PathRemoveFileSpecW(icon)) {
        const int n = lstrlenW(icon);
        lstrcatW(icon, L"\\LiteShell.png");
        if (PathFileExistsW(icon)) {
            RegSetKeyValueW(HKEY_CURRENT_USER, key, L"IconUri", REG_SZ, icon, (lstrlenW(icon) + 1) * sizeof(wchar_t));
            return;
        }
        icon[n] = 0;
    }
}

HRESULT Show(const wchar_t* xml, bool* off)
{
    Ref<IToastNotificationManagerStatics> manager;
    Ref<IToastNotificationFactory> factory;
    Ref<IToastNotifier> notifier;
    Ref<IInspectable> object;
    Ref<IXmlDocument> doc;
    Ref<IXmlDocumentIO> io;
    Ref<IToastNotification> toast;
    Ref<IToastNotification2> toast2;
    HRESULT hr = RoGetActivationFactory(String(RuntimeClass_Windows_UI_Notifications_ToastNotificationManager).h,
                                        __uuidof(IToastNotificationManagerStatics), manager.Out());
    if (SUCCEEDED(hr)) hr = manager->CreateToastNotifierWithId(String(LITESHELL_APP_ID).h, &notifier.p);
    if (SUCCEEDED(hr)) hr = RoActivateInstance(String(RuntimeClass_Windows_Data_Xml_Dom_XmlDocument).h, &object.p);
    if (SUCCEEDED(hr)) hr = object->QueryInterface(__uuidof(IXmlDocumentIO), io.Out());
    if (SUCCEEDED(hr)) hr = object->QueryInterface(__uuidof(IXmlDocument), doc.Out());
    if (SUCCEEDED(hr)) hr = io->LoadXml(String(xml).h);
    if (SUCCEEDED(hr))
        hr = RoGetActivationFactory(String(RuntimeClass_Windows_UI_Notifications_ToastNotification).h,
                                    __uuidof(IToastNotificationFactory), factory.Out());
    if (SUCCEEDED(hr)) hr = factory->CreateToastNotification(doc.p, &toast.p);
    if (SUCCEEDED(hr) && SUCCEEDED(toast->QueryInterface(__uuidof(IToastNotification2), toast2.Out())))
        toast2->put_Tag(String(L"capture").h);   // the next one with this tag takes its place
    NotificationSetting setting = NotificationSetting_Enabled;
    if (SUCCEEDED(hr) && SUCCEEDED(notifier->get_Setting(&setting))) *off = setting != NotificationSetting_Enabled;
    if (SUCCEEDED(hr) && !*off) hr = notifier->Show(toast.p);
    return hr;
}

}   // namespace

bool NotifyShow(const ::Notification& n)
{
    static Xml x;
    x.len = 0;
    x.full = false;
    x.Raw(L"<toast activationType=\"protocol\"");
    if (n.file) x.Raw(L" launch=\""), x.Url(n.file, false), x.Raw(L"\"");
    x.Raw(L"><visual><binding template=\"ToastGeneric\"><text>");
    x.Text(n.title);
    x.Raw(L"</text>");
    if (n.text) x.Raw(L"<text>"), x.Text(n.text), x.Raw(L"</text>");
    if (n.image) x.Raw(L"<image placement=\"hero\" src=\""), x.Url(n.image, false), x.Raw(L"\"/>");
    x.Raw(L"</binding></visual>");
    if (n.file) {
        x.Raw(L"<actions><action content=\"Open\" activationType=\"protocol\" arguments=\"");
        x.Url(n.file, false);
        x.Raw(L"\"/><action content=\"Show in folder\" activationType=\"protocol\" arguments=\"");
        x.Url(n.file, true);
        x.Raw(L"\"/></actions>");
    }
    x.Raw(L"<audio silent=\"true\"/></toast>");
    if (x.full) return false;

    RegisterApp();
    const HRESULT ro = RoInitialize(RO_INIT_SINGLETHREADED);   // fails harmlessly when COM already runs multithreaded
    bool off = false;
    const HRESULT hr = Show(x.s, &off);
    if (SUCCEEDED(ro)) RoUninitialize();
    if (FAILED(hr)) LogError(L"notification failed (0x%08lX)", (unsigned long)hr);
    return SUCCEEDED(hr) && !off;
}
