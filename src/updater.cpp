#include "updater.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")

namespace ap {
namespace {

constexpr wchar_t kApiHost[] = L"api.github.com";
constexpr wchar_t kApiPath[] = L"/repos/wangyitu1999/agent-pulse/releases/latest";
constexpr wchar_t kUserAgent[] = L"AgentPulse-UpdateCheck";
constexpr DWORD kTimeoutMs = 5000;
constexpr size_t kMaxResponseBytes = 1024 * 1024; // 1 MB safety cap

class WinHttpHandle {
public:
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET handle) : handle_(handle) {}
    ~WinHttpHandle() { reset(); }

    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;

    WinHttpHandle(WinHttpHandle&& other) noexcept : handle_(other.handle_) {
        other.handle_ = nullptr;
    }
    WinHttpHandle& operator=(WinHttpHandle&& other) noexcept {
        if (this != &other) {
            reset();
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }

    HINTERNET get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }

    void reset(HINTERNET h = nullptr) {
        if (handle_) {
            WinHttpCloseHandle(handle_);
        }
        handle_ = h;
    }

private:
    HINTERNET handle_ = nullptr;
};

std::wstring utf8_to_wide_local(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

std::wstring format_winhttp_error(const wchar_t* stage, DWORD err) {
    std::wstring msg = stage ? std::wstring(stage) : L"WinHTTP error";
    msg += L": ";
    switch (err) {
    case ERROR_WINHTTP_TIMEOUT:
        msg += L"request timed out";
        break;
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        msg += L"could not resolve host";
        break;
    case ERROR_WINHTTP_CANNOT_CONNECT:
        msg += L"cannot connect to server";
        break;
    case ERROR_WINHTTP_CONNECTION_ERROR:
        msg += L"connection reset or interrupted";
        break;
    case ERROR_WINHTTP_SECURE_FAILURE:
        msg += L"TLS/SSL handshake failed";
        break;
    default: {
        wchar_t buf[256] = {};
        HMODULE winhttpMod = GetModuleHandleW(L"winhttp.dll");
        DWORD flags = FORMAT_MESSAGE_IGNORE_INSERTS |
                      (winhttpMod ? FORMAT_MESSAGE_FROM_HMODULE : FORMAT_MESSAGE_FROM_SYSTEM);
        DWORD len = FormatMessageW(flags, winhttpMod, err, 0, buf,
                                   static_cast<DWORD>(std::size(buf) - 1), nullptr);
        if (len > 0) {
            std::wstring sysMsg(buf, len);
            while (!sysMsg.empty() && (sysMsg.back() == L'\r' || sysMsg.back() == L'\n' || sysMsg.back() == L' ')) {
                sysMsg.pop_back();
            }
            msg += sysMsg;
        } else {
            msg += L"error code " + std::to_wstring(err);
        }
        break;
    }
    }
    return msg;
}

bool is_json_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool parse_hex4(const std::string& json, size_t pos, uint32_t& out) {
    if (pos + 4 > json.size()) return false;
    uint32_t val = 0;
    for (size_t i = 0; i < 4; ++i) {
        char c = json[pos + i];
        val <<= 4;
        if (c >= '0' && c <= '9') {
            val |= static_cast<uint32_t>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            val |= static_cast<uint32_t>(10 + (c - 'a'));
        } else if (c >= 'A' && c <= 'F') {
            val |= static_cast<uint32_t>(10 + (c - 'A'));
        } else {
            return false;
        }
    }
    out = val;
    return true;
}

void append_utf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

// Parses a JSON string starting at json[pos] == '"'.
// Advances pos to the index right after the closing '"'.
bool parse_json_string(const std::string& json, size_t& pos, std::string& out) {
    if (pos >= json.size() || json[pos] != '"') return false;
    ++pos;
    out.clear();
    while (pos < json.size()) {
        char c = json[pos++];
        if (c == '"') {
            return true;
        }
        if (c == '\\') {
            if (pos >= json.size()) return false;
            char esc = json[pos++];
            switch (esc) {
            case '"':  out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/':  out.push_back('/'); break;
            case 'b':  out.push_back('\b'); break;
            case 'f':  out.push_back('\f'); break;
            case 'n':  out.push_back('\n'); break;
            case 'r':  out.push_back('\r'); break;
            case 't':  out.push_back('\t'); break;
            case 'u': {
                uint32_t cp = 0;
                if (!parse_hex4(json, pos, cp)) return false;
                pos += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (pos + 2 <= json.size() && json[pos] == '\\' && json[pos + 1] == 'u') {
                        uint32_t low = 0;
                        if (parse_hex4(json, pos + 2, low) && low >= 0xDC00 && low <= 0xDFFF) {
                            pos += 6;
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        }
                    }
                }
                append_utf8(out, cp);
                break;
            }
            default:
                return false;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

// Extracts a top-level string field value from a JSON object without external libs.
bool extract_json_top_level_string(const std::string& json, const std::string& key, std::string& valueOut) {
    int braceDepth = 0;
    int bracketDepth = 0;
    bool expectKey = false;
    size_t i = 0;
    const size_t n = json.size();

    while (i < n) {
        char c = json[i];
        if (is_json_ws(c)) {
            ++i;
            continue;
        }
        if (c == '"') {
            if (braceDepth == 1 && bracketDepth == 0 && expectKey) {
                std::string parsedKey;
                if (!parse_json_string(json, i, parsedKey)) return false;
                while (i < n && is_json_ws(json[i])) ++i;
                if (i >= n || json[i] != ':') return false;
                ++i;
                while (i < n && is_json_ws(json[i])) ++i;
                if (parsedKey == key) {
                    if (i < n && json[i] == '"') {
                        return parse_json_string(json, i, valueOut);
                    }
                    return false;
                }
                expectKey = false;
                continue;
            } else {
                std::string dummy;
                if (!parse_json_string(json, i, dummy)) return false;
                continue;
            }
        }
        if (c == '{') {
            ++braceDepth;
            if (braceDepth == 1 && bracketDepth == 0) {
                expectKey = true;
            }
            ++i;
            continue;
        }
        if (c == '}') {
            --braceDepth;
            if (braceDepth < 0) return false;
            if (braceDepth == 1 && bracketDepth == 0) {
                expectKey = false;
            }
            ++i;
            continue;
        }
        if (c == '[') {
            ++bracketDepth;
            ++i;
            continue;
        }
        if (c == ']') {
            --bracketDepth;
            if (bracketDepth < 0) return false;
            ++i;
            continue;
        }
        if (c == ',' && braceDepth == 1 && bracketDepth == 0) {
            expectKey = true;
            ++i;
            continue;
        }
        ++i;
    }
    return false;
}

std::wstring strip_leading_v(const std::wstring& raw) {
    size_t start = 0;
    while (start < raw.size() && (raw[start] == L' ' || raw[start] == L'\t' ||
                                  raw[start] == L'\r' || raw[start] == L'\n')) {
        ++start;
    }
    if (start < raw.size() && (raw[start] == L'v' || raw[start] == L'V')) {
        ++start;
    }
    size_t end = raw.size();
    while (end > start && (raw[end - 1] == L' ' || raw[end - 1] == L'\t' ||
                           raw[end - 1] == L'\r' || raw[end - 1] == L'\n')) {
        --end;
    }
    return raw.substr(start, end - start);
}

struct ParsedVersion {
    std::vector<uint64_t> nums;
    bool hasPrerelease = false;
};

ParsedVersion parse_semver(const std::wstring& raw) {
    ParsedVersion pv;
    std::wstring v = strip_leading_v(raw);
    size_t i = 0;
    while (i < v.size()) {
        if (v[i] == L'-') {
            pv.hasPrerelease = true;
            break;
        }
        if (v[i] == L'+') {
            break;
        }
        if (v[i] < L'0' || v[i] > L'9') {
            break;
        }
        uint64_t part = 0;
        while (i < v.size() && v[i] >= L'0' && v[i] <= L'9') {
            if (part <= (UINT64_MAX - 9) / 10) {
                part = part * 10 + static_cast<uint64_t>(v[i] - L'0');
            }
            ++i;
        }
        pv.nums.push_back(part);
        if (i < v.size() && v[i] == L'.') {
            ++i;
        } else if (i < v.size() && v[i] == L'-') {
            pv.hasPrerelease = true;
            break;
        } else {
            break;
        }
    }
    return pv;
}

bool is_newer_version(const std::wstring& latestRaw, const std::wstring& currentRaw) {
    ParsedVersion latest = parse_semver(latestRaw);
    ParsedVersion current = parse_semver(currentRaw);
    if (latest.nums.empty()) return false;

    const size_t maxLen = std::max(latest.nums.size(), current.nums.size());
    for (size_t i = 0; i < maxLen; ++i) {
        uint64_t l = (i < latest.nums.size()) ? latest.nums[i] : 0;
        uint64_t c = (i < current.nums.size()) ? current.nums[i] : 0;
        if (l > c) return true;
        if (l < c) return false;
    }
    // Same numeric version: stable release is newer than prerelease.
    if (current.hasPrerelease && !latest.hasPrerelease) return true;
    return false;
}

bool is_valid_github_url(const std::wstring& url) {
    constexpr wchar_t kPrefix[] = L"https://github.com/";
    constexpr size_t kPrefixLen = (sizeof(kPrefix) / sizeof(wchar_t)) - 1;
    if (url.size() <= kPrefixLen) return false;
    if (url.compare(0, kPrefixLen, kPrefix) != 0) return false;
    for (wchar_t ch : url) {
        if (ch <= 0x20 || ch == 0x7F) return false;
    }
    return true;
}

} // namespace

UpdateCheckResult check_latest_release(const std::wstring& currentVersion) {
    UpdateCheckResult result;
    result.currentVersion = currentVersion;

#ifdef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
    DWORD accessType = WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
#else
    DWORD accessType = WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
#endif

    WinHttpHandle session(WinHttpOpen(kUserAgent, accessType,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session && accessType != WINHTTP_ACCESS_TYPE_DEFAULT_PROXY) {
        session.reset(WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    }
    if (!session) {
        result.errorMsg = format_winhttp_error(L"WinHttpOpen failed", GetLastError());
        return result;
    }

    WinHttpSetTimeouts(session.get(), kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs);

    DWORD secProtocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
    secProtocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
    WinHttpSetOption(session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS,
                     &secProtocols, sizeof(secProtocols));

    WinHttpHandle connect(WinHttpConnect(session.get(), kApiHost,
                                         INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connect) {
        result.errorMsg = format_winhttp_error(L"Connection failed", GetLastError());
        return result;
    }

    WinHttpHandle request(WinHttpOpenRequest(
        connect.get(), L"GET", kApiPath, nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request) {
        result.errorMsg = format_winhttp_error(L"Request creation failed", GetLastError());
        return result;
    }

    constexpr wchar_t kHeaders[] =
        L"Accept: application/vnd.github+json\r\n"
        L"X-GitHub-Api-Version: 2022-11-28\r\n";

    BOOL ok = WinHttpSendRequest(request.get(), kHeaders, static_cast<DWORD>(-1),
                                 WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (!ok) {
        result.errorMsg = format_winhttp_error(L"Request failed", GetLastError());
        return result;
    }

    ok = WinHttpReceiveResponse(request.get(), nullptr);
    if (!ok) {
        result.errorMsg = format_winhttp_error(L"Response failed", GetLastError());
        return result;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(request.get(),
                             WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize,
                             WINHTTP_NO_HEADER_INDEX)) {
        result.errorMsg = format_winhttp_error(L"Failed to read HTTP status", GetLastError());
        return result;
    }

    if (statusCode == 403 || statusCode == 429) {
        result.errorMsg = L"GitHub API rate limit exceeded (HTTP " +
                          std::to_wstring(statusCode) + L").";
        return result;
    }
    if (statusCode == 407) {
        result.errorMsg = L"Proxy authentication required (HTTP 407).";
        return result;
    }
    if (statusCode == 404) {
        result.errorMsg = L"No published release found (HTTP 404).";
        return result;
    }
    if (statusCode != 200) {
        result.errorMsg = L"GitHub API returned HTTP " + std::to_wstring(statusCode) + L".";
        return result;
    }

    std::string body;
    body.reserve(4096);
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.get(), &available)) {
            result.errorMsg = format_winhttp_error(L"Failed reading response size", GetLastError());
            return result;
        }
        if (available == 0) {
            break;
        }
        if (body.size() + available > kMaxResponseBytes) {
            result.errorMsg = L"Update response exceeded size limit.";
            return result;
        }
        const size_t offset = body.size();
        body.resize(offset + available);
        DWORD downloaded = 0;
        if (!WinHttpReadData(request.get(), body.data() + offset, available, &downloaded)) {
            result.errorMsg = format_winhttp_error(L"Failed reading response body", GetLastError());
            return result;
        }
        body.resize(offset + downloaded);
        if (downloaded == 0) {
            break;
        }
    }

    std::string tagUtf8;
    std::string urlUtf8;
    if (!extract_json_top_level_string(body, "tag_name", tagUtf8) || tagUtf8.empty()) {
        result.errorMsg = L"Release response missing tag_name.";
        return result;
    }
    if (!extract_json_top_level_string(body, "html_url", urlUtf8) || urlUtf8.empty()) {
        result.errorMsg = L"Release response missing html_url.";
        return result;
    }

    const std::wstring latestTag = utf8_to_wide_local(tagUtf8);
    const std::wstring releaseUrl = utf8_to_wide_local(urlUtf8);

    if (!is_valid_github_url(releaseUrl)) {
        result.errorMsg = L"Release URL failed validation.";
        return result;
    }

    result.latestVersion = strip_leading_v(latestTag);
    if (result.latestVersion.empty()) {
        result.errorMsg = L"Release tag_name is empty.";
        return result;
    }

    result.releaseUrl = releaseUrl;
    result.hasUpdate = is_newer_version(result.latestVersion, currentVersion);
    result.ok = true;
    return result;
}

} // namespace ap
