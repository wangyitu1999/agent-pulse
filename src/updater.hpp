#pragma once
#include <string>

namespace ap {

struct UpdateCheckResult {
    bool ok = false;
    bool hasUpdate = false;
    std::wstring currentVersion;
    std::wstring latestVersion;
    std::wstring releaseUrl;
    std::wstring errorMsg;
};

// Synchronously queries GitHub Releases API via WinHTTP (5s timeout).
// Must ONLY be called on demand from a worker thread (never at startup).
UpdateCheckResult check_latest_release(const std::wstring& currentVersion = L"1.1.1");

} // namespace ap
