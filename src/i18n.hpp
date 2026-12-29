#pragma once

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

} // namespace ap
