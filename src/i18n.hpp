#pragma once

#include <cstdio>
#include <string>
#include <windows.h>

namespace ap {

// Language mode: 0 = Auto (follow Windows UI language), 1 = Chinese, 2 = English
inline bool resolve_is_chinese(int langMode) {
    if (langMode == 1) return true;
    if (langMode == 2) return false;
    LANGID lid = GetUserDefaultUILanguage();
    return PRIMARYLANGID(lid) == LANG_CHINESE;
}

inline const wchar_t* tr(bool zh, const wchar_t* zhText, const wchar_t* enText) {
    return zh ? zhText : enText;
}

inline std::wstring format_relative_time_i18n(int64_t epochSec, int64_t nowSec, bool zh) {
    if (epochSec <= 0) return L"";
    int64_t diff = nowSec - epochSec;
    if (diff < 0) diff = 0;
    if (diff < 5) return zh ? L"刚刚" : L"now";
    if (diff < 60) return std::to_wstring(diff) + L"s";
    if (diff < 3600) return std::to_wstring(diff / 60) + L"m";
    if (diff < 86400) return std::to_wstring(diff / 3600) + L"h";
    return std::to_wstring(diff / 86400) + L"d";
}

inline std::wstring format_duration_i18n(int64_t sec) {
    if (sec <= 0) return L"";
    if (sec < 60) return std::to_wstring(sec) + L"s";
    if (sec < 3600) {
        int64_t m = sec / 60;
        int64_t s = sec % 60;
        if (s == 0) return std::to_wstring(m) + L"m";
        wchar_t buf[32]{};
        swprintf_s(buf, L"%lldm%02llds", static_cast<long long>(m), static_cast<long long>(s));
        return buf;
    }
    int64_t h = sec / 3600;
    int64_t m = (sec % 3600) / 60;
    wchar_t buf[32]{};
    swprintf_s(buf, L"%lldh%02lldm", static_cast<long long>(h), static_cast<long long>(m));
    return buf;
}

inline std::wstring format_tokens_compact(int64_t tokens) {
    if (tokens <= 0) return L"";
    wchar_t buf[32]{};
    if (tokens >= 1000000) {
        swprintf_s(buf, L"%.1fM", static_cast<double>(tokens) / 1000000.0);
    } else if (tokens >= 1000) {
        swprintf_s(buf, L"%.1fK", static_cast<double>(tokens) / 1000.0);
    } else {
        swprintf_s(buf, L"%lld", static_cast<long long>(tokens));
    }
    return buf;
}

} // namespace ap
