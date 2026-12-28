// Stub until agent setup's file replaces it.
#pragma once

struct Update { std::wstring version, notes, setupUrl, sumsUrl; uint64_t size = 0; };
winrt::Windows::Foundation::IAsyncAction FindUpdate(std::shared_ptr<Update> result);   // empty version: up to date. Throws hresult_error
winrt::Windows::Foundation::IAsyncAction InstallUpdate(Update update, std::function<void(double)> progress);
int CompareVersions(std::wstring_view a, std::wstring_view b);
