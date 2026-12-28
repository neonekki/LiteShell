// Stub until agent setup's file replaces it.
#include "pch.h"
#include "Updater.h"

winrt::Windows::Foundation::IAsyncAction FindUpdate(std::shared_ptr<Update>) { co_return; }
winrt::Windows::Foundation::IAsyncAction InstallUpdate(Update, std::function<void(double)>) { co_return; }
int CompareVersions(std::wstring_view a, std::wstring_view b) { return a.compare(b); }
