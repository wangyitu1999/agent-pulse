#include "types.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <shlobj.h>

namespace ap {

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::string wide_to_utf8(const std::wstring& s) {
    if (s.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring normalize_path(const std::wstring& raw) {
    std::wstring p = raw;
    // Strip \\?\ prefix
    if (p.rfind(L"\\\\?\\", 0) == 0) {
        p = p.substr(4);
    }
    for (wchar_t& c : p) {
        if (c == L'/') c = L'\\';
    }
    while (p.size() > 3 && p.back() == L'\\') {
        p.pop_back();
    }
    // Lowercase for comparison? Keep display case, provide lower helper when comparing.
    return p;
}

std::wstring folder_basename(const std::wstring& path) {
    std::wstring p = normalize_path(path);
    if (p.empty()) return L"workspace";
    while (p.size() > 1 && p.back() == L'\\') p.pop_back();
    size_t pos = p.find_last_of(L'\\');
    if (pos == std::wstring::npos || pos + 1 >= p.size()) return p;
    return p.substr(pos + 1);
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::wstring decode_file_uri(const std::string& uri) {
    std::string s = uri;
    if (s.rfind("file:///", 0) == 0) {
        s = s.substr(8);
    } else if (s.rfind("file://", 0) == 0) {
        s = s.substr(7);
    }
    std::string decoded;
    decoded.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int hi = hex_val(s[i + 1]);
            int lo = hex_val(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                decoded.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        decoded.push_back(s[i]);
    }
    return normalize_path(utf8_to_wide(decoded));
}

std::wstring truncate_text(const std::wstring& s, size_t maxChars) {
    std::wstring clean;
    clean.reserve(std::min(s.size(), maxChars + 4));
    bool prevSpace = false;
    for (wchar_t c : s) {
        if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
        if (c == L' ') {
            if (prevSpace || clean.empty()) continue;
            prevSpace = true;
        } else {
            prevSpace = false;
        }
        clean.push_back(c);
        if (clean.size() >= maxChars + 2) break;
    }
    while (!clean.empty() && clean.back() == L' ') clean.pop_back();
    if (clean.size() > maxChars) {
        clean.resize(maxChars > 1 ? maxChars - 1 : maxChars);
        clean.push_back(L'\x2026'); // ellipsis …
    }
    return clean;
}

int64_t now_epoch_sec() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return filetime_to_epoch_sec(ft);
}

int64_t filetime_to_epoch_sec(const FILETIME& ft) {
    ULARGE_INTEGER ull{};
    ull.LowPart = ft.dwLowDateTime;
    ull.HighPart = ft.dwHighDateTime;
    constexpr uint64_t EPOCH_DIFF_100NS = 116444736000000000ULL;
    if (ull.QuadPart < EPOCH_DIFF_100NS) return 0;
    return static_cast<int64_t>((ull.QuadPart - EPOCH_DIFF_100NS) / 10000000ULL);
}

int64_t get_file_mtime_epoch(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        return 0;
    }
    return filetime_to_epoch_sec(fad.ftLastWriteTime);
}

int64_t parse_iso8601_utc_epoch(const std::string& iso) {
    // Supports "YYYY-MM-DD HH:MM:SS..." or "YYYY-MM-DDTHH:MM:SS..."
    if (iso.size() < 19) return 0;
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    if (sscanf_s(iso.c_str(), "%4d-%2d-%2d%*c%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &se) != 6) {
        return 0;
    }
    SYSTEMTIME st{};
    st.wYear = static_cast<WORD>(y);
    st.wMonth = static_cast<WORD>(mo);
    st.wDay = static_cast<WORD>(d);
    st.wHour = static_cast<WORD>(h);
    st.wMinute = static_cast<WORD>(mi);
    st.wSecond = static_cast<WORD>(se);
    FILETIME ft{};
    if (!SystemTimeToFileTime(&st, &ft)) return 0;
    int64_t epoch = filetime_to_epoch_sec(ft);

    // Check optional timezone offset (+HH:MM or -HH:MM) after fractional seconds
    size_t tzPos = iso.find_first_of("+-", 19);
    if (tzPos != std::string::npos && tzPos + 5 < iso.size()) {
        int tzH = 0, tzM = 0;
        if (sscanf_s(iso.c_str() + tzPos + 1, "%2d:%2d", &tzH, &tzM) == 2) {
            int64_t offset = static_cast<int64_t>(tzH) * 3600 + static_cast<int64_t>(tzM) * 60;
            if (iso[tzPos] == '+') epoch -= offset;
            else epoch += offset;
        }
    }
    return epoch;
}

std::wstring format_relative_time(int64_t epochSec, int64_t nowSec) {
    if (epochSec <= 0) return L"";
    int64_t diff = nowSec - epochSec;
    if (diff < 0) diff = 0;
    if (diff < 5) return L"刚刚";
    if (diff < 60) return std::to_wstring(diff) + L"s";
    if (diff < 3600) return std::to_wstring(diff / 60) + L"m";
    if (diff < 86400) return std::to_wstring(diff / 3600) + L"h";
    return std::to_wstring(diff / 86400) + L"d";
}

std::wstring get_user_home_dir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return std::wstring(buf, n);
    PWSTR path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &path)) && path) {
        std::wstring res(path);
        CoTaskMemFree(path);
        return res;
    }
    return L"C:\\Users\\Default";
}

std::wstring get_exe_dir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring full(buf, n);
    size_t pos = full.find_last_of(L'\\');
    return (pos != std::wstring::npos) ? full.substr(0, pos) : L".";
}

static std::string read_small_text_file(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    char buf[512]{};
    DWORD got = 0;
    std::string out;
    if (ReadFile(h, buf, sizeof(buf) - 1, &got, nullptr) && got > 0) {
        out.assign(buf, got);
    }
    CloseHandle(h);
    return out;
}

std::wstring read_git_branch(const std::wstring& workspacePath) {
    std::wstring dir = normalize_path(workspacePath);
    if (dir.empty()) return {};

    // Walk up to 4 levels to find .git directory or worktree .git file
    for (int depth = 0; depth < 4 && !dir.empty(); ++depth) {
        std::wstring gitEntry = dir + L"\\.git";
        DWORD attr = GetFileAttributesW(gitEntry.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES) {
            std::wstring headPath;
            if (attr & FILE_ATTRIBUTE_DIRECTORY) {
                headPath = gitEntry + L"\\HEAD";
            } else {
                // Worktree / submodule: .git is a text file with "gitdir: <path>"
                std::string txt = read_small_text_file(gitEntry);
                const std::string prefix = "gitdir:";
                if (txt.rfind(prefix, 0) == 0) {
                    std::string rel = txt.substr(prefix.size());
                    while (!rel.empty() && (rel.front() == ' ' || rel.front() == '\t')) rel.erase(rel.begin());
                    while (!rel.empty() && (rel.back() == '\r' || rel.back() == '\n' || rel.back() == ' ')) rel.pop_back();
                    std::wstring wrel = normalize_path(utf8_to_wide(rel));
                    if (wrel.size() >= 2 && wrel[1] == L':') headPath = wrel + L"\\HEAD";
                    else headPath = dir + L"\\" + wrel + L"\\HEAD";
                }
            }
            if (!headPath.empty()) {
                std::string head = read_small_text_file(headPath);
                while (!head.empty() && (head.back() == '\r' || head.back() == '\n' || head.back() == ' ')) {
                    head.pop_back();
                }
                const std::string refPrefix = "ref: refs/heads/";
                if (head.rfind(refPrefix, 0) == 0) {
                    return truncate_text(utf8_to_wide(head.substr(refPrefix.size())), 26);
                }
                const std::string anyRef = "ref: ";
                if (head.rfind(anyRef, 0) == 0) {
                    size_t sl = head.find_last_of('/');
                    std::string b = (sl != std::string::npos) ? head.substr(sl + 1) : head.substr(anyRef.size());
                    return truncate_text(utf8_to_wide(b), 26);
                }
                if (head.size() >= 7) {
                    return utf8_to_wide(head.substr(0, 7)); // detached HEAD short SHA
                }
            }
            return {};
        }
        size_t pos = dir.find_last_of(L'\\');
        if (pos == std::wstring::npos || pos <= 2) break;
        dir = dir.substr(0, pos);
    }
    return {};
}

static std::wstring format_effort_label(const std::wstring& eff) {
    if (eff.empty()) return {};
    std::wstring low = eff;
    for (wchar_t& c : low) c = static_cast<wchar_t>(towlower(c));
    if (low == L"xhigh" || low == L"extra" || low == L"extra_high" || low == L"extra-high") return L"XHigh";
    if (low == L"high") return L"High";
    if (low == L"medium" || low == L"med") return L"Medium";
    if (low == L"low") return L"Low";
    if (low == L"minimal" || low == L"min") return L"Min";
    if (low == L"max") return L"Max";
    std::wstring out = low;
    if (!out.empty()) out[0] = static_cast<wchar_t>(towupper(out[0]));
    return out;
}

std::wstring format_pretty_model(const std::wstring& rawModel, const std::wstring& effort) {
    if (rawModel.empty()) return {};

    // Already human-formatted (contains spaces, e.g. "Gemini Neon (High)" or "Gemini 4 Neon (Medium)")
    if (rawModel.find(L' ') != std::wstring::npos) {
        std::wstring s = rawModel;
        // Convert trailing " (High)" / " (Medium)" / " (XHigh)" to clean " High" / " Medium"
        size_t lp = s.rfind(L" (");
        if (lp != std::wstring::npos && s.back() == L')') {
            std::wstring inside = s.substr(lp + 2, s.size() - lp - 3);
            std::wstring niceEff = format_effort_label(inside);
            std::wstring lowIn = inside;
            for (wchar_t& c : lowIn) c = static_cast<wchar_t>(towlower(c));
            if (lowIn == L"high" || lowIn == L"medium" || lowIn == L"low" ||
                lowIn == L"xhigh" || lowIn == L"extra" || lowIn == L"minimal") {
                s = s.substr(0, lp) + L" " + niceEff;
            }
        }
        std::wstring niceExtra = format_effort_label(effort);
        if (!niceExtra.empty() && s.find(niceExtra) == std::wstring::npos) {
            s += L" " + niceExtra;
        }
        return s;
    }

    // Tokenize slug by '-' or '_' (e.g. "gpt-6.3-astra", "claude-sonnet-4-6", "deepseek-flash")
    std::vector<std::wstring> parts;
    std::wstring cur;
    for (wchar_t c : rawModel) {
        if (c == L'-' || c == L'_') {
            if (!cur.empty()) { parts.push_back(cur); cur.clear(); }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) parts.push_back(cur);
    if (parts.empty()) return rawModel;

    auto isDigits = [](const std::wstring& w) {
        if (w.empty()) return false;
        for (wchar_t c : w) if (c < L'0' || c > L'9') return false;
        return true;
    };
    auto isVersionLike = [](const std::wstring& w) {
        if (w.empty() || w[0] < L'0' || w[0] > L'9') return false;
        for (wchar_t c : w) if (!((c >= L'0' && c <= L'9') || c == L'.')) return false;
        return true;
    };

    std::wstring out;
    for (size_t i = 0; i < parts.size(); ++i) {
        std::wstring low = parts[i];
        for (wchar_t& c : low) c = static_cast<wchar_t>(towlower(c));

        // Skip trailing 8-digit date stamps like "20250514"
        if (low.size() == 8 && isDigits(low)) continue;

        // "gpt" + "6.3" -> "GPT-6.3"
        if (low == L"gpt" && i + 1 < parts.size() && isVersionLike(parts[i + 1])) {
            if (!out.empty()) out += L" ";
            out += L"GPT-" + parts[i + 1];
            ++i;
            continue;
        }

        // Consecutive single/double digits like "claude-sonnet-4-6" -> "4.6"
        if (isDigits(low) && i + 1 < parts.size() && isDigits(parts[i + 1]) &&
            low.size() <= 2 && parts[i + 1].size() <= 2) {
            if (!out.empty()) out += L" ";
            out += low + L"." + parts[i + 1];
            ++i;
            continue;
        }

        std::wstring word;
        if (low == L"gpt") word = L"GPT";
        else if (low == L"deepseek") word = L"DeepSeek";
        else if (low == L"codex") word = L"Codex";
        else if (low == L"openai") word = L"OpenAI";
        else if (low == L"claude") word = L"Claude";
        else if (low == L"gemini") word = L"Gemini";
        else if (low == L"o1" || low == L"o3" || low == L"o4") word = low;
        else {
            word = low;
            if (!word.empty()) word[0] = static_cast<wchar_t>(towupper(word[0]));
        }

        if (!out.empty()) out += L" ";
        out += word;
    }

    std::wstring niceEff = format_effort_label(effort);
    if (!niceEff.empty()) {
        out += L" " + niceEff;
    }
    return out;
}

} // namespace ap
