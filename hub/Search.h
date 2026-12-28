// The search box over every setting: labels, descriptions and the words for what a page adds itself.
#pragma once

struct Hit {
    std::wstring label, place, words;   // place: "Taskbar, Material"
    int page;
    std::wstring setting;               // HubPage::Show
};

winrt::Windows::Foundation::Collections::IVector<winrt::Windows::Foundation::IInspectable> SearchResults(std::wstring const& query);
Hit const* SearchHit(winrt::Windows::Foundation::IInspectable const& chosen);   // null for "No results"
