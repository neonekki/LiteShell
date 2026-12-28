#pragma once

#include "MainWindow.g.h"
#include "Page.h"

namespace winrt::LiteShellHub::implementation
{
    // The shell around the pages: title bar with search, navigation, the look, and the window's place.
    struct MainWindow : MainWindowT<MainWindow>
    {
        MainWindow();

        void Go(int page, std::wstring const& setting = L"", bool back = false);
        void ApplyLook();
        void SetStatus(SuiteStatus const& status);
        void Tell(std::vector<std::function<void()>> HubPage::* event);   // calls the open page's listeners
        void Say(winrt::Microsoft::UI::Xaml::Controls::InfoBarSeverity severity, std::wstring const& text) { if (m_page) m_page->Say(severity, text); }

        HWND hwnd = nullptr;
        SuiteStatus status;
        UpdateState update;
        bool startGaveUp = false, restarting = false, closed = false;

    private:
        void InitializeTitleBar();
        void InitializeNavigation();
        void InitializeSearch();
        void Place();
        void SavePlace();
        void Welcome();
        void FirstFrame();
        void Swap(std::shared_ptr<HubPage> page);
        void SelectItem(int page);
        static LRESULT CALLBACK WindowProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR self);

        std::shared_ptr<HubPage> m_page;
        std::vector<int> m_back;           // pages behind this one
        std::wstring m_material;
        bool m_selecting = false;          // the navigation follows the page, not the other way round
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer m_startMissing{ nullptr };
        winrt::event_token m_rendered{};
    };
}

namespace winrt::LiteShellHub::factory_implementation
{
    struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow>
    {
    };
}
