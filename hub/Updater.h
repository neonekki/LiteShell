// Updates from the GitHub releases. Every exception carries a message for the user.
#pragma once
#include <winrt/Windows.Foundation.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

struct Update { std::wstring version, notes, setupUrl, sumsUrl; uint64_t size = 0; };

// The newest release above this build, or an empty version when there is none. Throws hresult_error when GitHub cannot be reached.
// Optional `etag` enables conditional GET (If-None-Match / 304 Not Modified).
winrt::Windows::Foundation::IAsyncAction FindUpdate(std::shared_ptr<Update> result, std::shared_ptr<std::wstring> etag = nullptr);

// Downloads, checks and starts setup, which closes the Hub and opens it again. `progress` gets 0 to 1 on the calling
// thread. Canceling the action stops the download.
winrt::Windows::Foundation::IAsyncAction InstallUpdate(Update update, std::function<void(double)> progress);

// Below 0, 0 or above 0. 1.0.0-beta.2 < 1.0.0-beta.10 < 1.0.0, like semver.org.
int CompareVersions(std::wstring_view a, std::wstring_view b);

// The SHA256 that sha256sum's text gives for the file `name`, or "".
std::wstring ListedHash(std::wstring_view sums, std::wstring_view name);
