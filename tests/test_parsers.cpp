#include "../src/i18n.hpp"
#include "../src/types.hpp"

#include <cstdint>
#include <iostream>
#include <string>

namespace {

int g_passed = 0;
int g_failed = 0;

void fail_report(const char* name, int line, const std::string& detail) {
    ++g_failed;
    std::cerr << "[FAIL] " << name << " (line " << line << "): " << detail << "\n";
}

void expect_true(const char* name, int line, bool cond, const char* expr) {
    if (cond) {
        ++g_passed;
    } else {
        fail_report(name, line, std::string("expected true: ") + expr);
    }
}

void expect_eq_wstr(const char* name, int line,
                    const std::wstring& actual, const std::wstring& expected) {
    if (actual == expected) {
        ++g_passed;
    } else {
        fail_report(name, line,
                    "expected \"" + ap::wide_to_utf8(expected) +
                    "\", got \"" + ap::wide_to_utf8(actual) + "\"");
    }
}

void expect_eq_i64(const char* name, int line, int64_t actual, int64_t expected) {
    if (actual == expected) {
        ++g_passed;
    } else {
        fail_report(name, line,
                    "expected " + std::to_string(expected) +
                    ", got " + std::to_string(actual));
    }
}

#define EXPECT_TRUE(expr) expect_true(__func__, __LINE__, (expr), #expr)
#define EXPECT_EQ_W(actual, expected) expect_eq_wstr(__func__, __LINE__, (actual), (expected))
#define EXPECT_EQ_I64(actual, expected) expect_eq_i64(__func__, __LINE__, (actual), (expected))

void test_normalize_path() {
    EXPECT_EQ_W(ap::normalize_path(L""), L"");
    EXPECT_EQ_W(ap::normalize_path(L"C:/projects/demo/app"), L"C:\\projects\\demo\\app");
    EXPECT_EQ_W(ap::normalize_path(L"D:\\work/sub\\dir"), L"D:\\work\\sub\\dir");
    EXPECT_EQ_W(ap::normalize_path(L"C:\\work\\demo\\"), L"C:\\work\\demo");
    EXPECT_EQ_W(ap::normalize_path(L"C:\\work\\demo\\\\"), L"C:\\work\\demo");
    EXPECT_EQ_W(ap::normalize_path(L"C:\\"), L"C:\\");
    EXPECT_EQ_W(ap::normalize_path(L"C:/"), L"C:\\");
    EXPECT_EQ_W(ap::normalize_path(L"\\\\?\\C:\\work\\demo\\"), L"C:\\work\\demo");
    EXPECT_EQ_W(ap::normalize_path(L"C:/Work/MyApp/"), L"C:\\Work\\MyApp");
}

void test_folder_basename() {
    EXPECT_EQ_W(ap::folder_basename(L""), L"workspace");
    EXPECT_EQ_W(ap::folder_basename(L"C:\\projects\\agent-pulse"), L"agent-pulse");
    EXPECT_EQ_W(ap::folder_basename(L"D:/workspace/demo-app/"), L"demo-app");
    EXPECT_EQ_W(ap::folder_basename(L"\\\\?\\C:\\workspace\\sample\\"), L"sample");
    EXPECT_EQ_W(ap::folder_basename(L"my-folder"), L"my-folder");
    EXPECT_EQ_W(ap::folder_basename(L"C:\\"), L"C:");
}

void test_decode_file_uri() {
    EXPECT_EQ_W(ap::decode_file_uri(""), L"");
    EXPECT_EQ_W(ap::decode_file_uri("file:///C:/projects/my%20app/"), L"C:\\projects\\my app");
    EXPECT_EQ_W(ap::decode_file_uri("file:///D:/work/hello%2Dworld/sub%20dir"),
                L"D:\\work\\hello-world\\sub dir");
    EXPECT_EQ_W(ap::decode_file_uri("file:///C:/dev/a%20b%2fc"), L"C:\\dev\\a b\\c");
    EXPECT_EQ_W(ap::decode_file_uri("file:///C:/dev/%E4%B8%AD%E6%96%87"),
                L"C:\\dev\\\u4E2D\u6587");
    EXPECT_EQ_W(ap::decode_file_uri("file:///C:/dev/100%ZZ"), L"C:\\dev\\100%ZZ");
    EXPECT_EQ_W(ap::decode_file_uri("file:///C:/dev/a%2"), L"C:\\dev\\a%2");
    EXPECT_EQ_W(ap::decode_file_uri("file://C:/dev/demo"), L"C:\\dev\\demo");
}

void test_truncate_text() {
    EXPECT_EQ_W(ap::truncate_text(L"", 10), L"");
    EXPECT_EQ_W(ap::truncate_text(L"   \r\n\t  ", 10), L"");
    EXPECT_EQ_W(ap::truncate_text(L"hello", 10), L"hello");
    EXPECT_EQ_W(ap::truncate_text(L"12345", 5), L"12345");
    EXPECT_EQ_W(ap::truncate_text(L"123456", 5), L"1234\x2026");
    EXPECT_EQ_W(ap::truncate_text(L"  hello\r\n\tworld  ", 20), L"hello world");
    EXPECT_EQ_W(ap::truncate_text(L"\u4F60\u597D\u4E16\u754C", 4),
                L"\u4F60\u597D\u4E16\u754C");
    EXPECT_EQ_W(ap::truncate_text(L"\u4F60\u597D\u4E16\u754C\u6D4B\u8BD5", 4),
                L"\u4F60\u597D\u4E16\x2026");
}

void test_parse_iso8601_utc_epoch() {
    EXPECT_EQ_I64(ap::parse_iso8601_utc_epoch("1970-01-01T00:00:00Z"), 0);
    EXPECT_EQ_I64(ap::parse_iso8601_utc_epoch("1970-01-01 00:01:05"), 65);
    EXPECT_EQ_I64(ap::parse_iso8601_utc_epoch("2024-01-01T00:00:00Z"), 1704067200);
    EXPECT_EQ_I64(ap::parse_iso8601_utc_epoch("2024-01-01T00:00:00.987Z"), 1704067200);
    EXPECT_EQ_I64(ap::parse_iso8601_utc_epoch("2024-01-01T08:00:00+08:00"), 1704067200);
    EXPECT_EQ_I64(ap::parse_iso8601_utc_epoch("2023-12-31T19:00:00-05:00"), 1704067200);
    EXPECT_EQ_I64(ap::parse_iso8601_utc_epoch("2024-01-01T08:00:00.123456+08:00"), 1704067200);
    EXPECT_EQ_I64(ap::parse_iso8601_utc_epoch(""), 0);
    EXPECT_EQ_I64(ap::parse_iso8601_utc_epoch("not-a-date"), 0);
    EXPECT_EQ_I64(ap::parse_iso8601_utc_epoch("2024-01-01"), 0);
    EXPECT_EQ_I64(ap::parse_iso8601_utc_epoch("2024-13-45T99:99:99Z"), 0);
}

void test_format_pretty_model() {
    EXPECT_EQ_W(ap::format_pretty_model(L""), L"");
    // Codex / OpenAI models
    EXPECT_EQ_W(ap::format_pretty_model(L"gpt-6.3-astra"), L"GPT-6.3 Astra");
    EXPECT_EQ_W(ap::format_pretty_model(L"gpt-6.3-astra", L"high"), L"GPT-6.3 Astra High");
    EXPECT_EQ_W(ap::format_pretty_model(L"gpt-5-codex", L"xhigh"), L"GPT-5 Codex XHigh");
    EXPECT_EQ_W(ap::format_pretty_model(L"o3-mini", L"medium"), L"o3 Mini Medium");
    // Antigravity / Gemini models
    EXPECT_EQ_W(ap::format_pretty_model(L"Gemini Neon (High)"), L"Gemini Neon High");
    EXPECT_EQ_W(ap::format_pretty_model(L"Gemini 4 Neon (Medium)"), L"Gemini 4 Neon Medium");
    EXPECT_EQ_W(ap::format_pretty_model(L"Gemini 4 Neon", L"low"), L"Gemini 4 Neon Low");
    EXPECT_EQ_W(ap::format_pretty_model(L"Gemini Neon (High)", L"high"), L"Gemini Neon High");
    EXPECT_EQ_W(ap::format_pretty_model(L"gemini-2.5-pro"), L"Gemini 2.5 Pro");
    // Claude models
    EXPECT_EQ_W(ap::format_pretty_model(L"claude-sonnet-4-6"), L"Claude Sonnet 4.6");
    EXPECT_EQ_W(ap::format_pretty_model(L"claude-sonnet-4-6", L"high"), L"Claude Sonnet 4.6 High");
    EXPECT_EQ_W(ap::format_pretty_model(L"claude-sonnet-4-20250514"), L"Claude Sonnet 4");
    EXPECT_EQ_W(ap::format_pretty_model(L"claude-opus-4-6-20250514", L"max"), L"Claude Opus 4.6 Max");
    // Other slugs
    EXPECT_EQ_W(ap::format_pretty_model(L"deepseek-flash", L"minimal"), L"DeepSeek Flash Min");
}

void test_format_relative_time() {
    const int64_t now = 1700000000;
    // Base format_relative_time (default ZH for <5s)
    EXPECT_EQ_W(ap::format_relative_time(0, now), L"");
    EXPECT_EQ_W(ap::format_relative_time(-10, now), L"");
    EXPECT_EQ_W(ap::format_relative_time(now + 100, now), L"\u521A\u521A");
    EXPECT_EQ_W(ap::format_relative_time(now - 4, now), L"\u521A\u521A");
    EXPECT_EQ_W(ap::format_relative_time(now - 5, now), L"5s");
    EXPECT_EQ_W(ap::format_relative_time(now - 59, now), L"59s");
    EXPECT_EQ_W(ap::format_relative_time(now - 60, now), L"1m");
    EXPECT_EQ_W(ap::format_relative_time(now - 3599, now), L"59m");
    EXPECT_EQ_W(ap::format_relative_time(now - 3600, now), L"1h");
    EXPECT_EQ_W(ap::format_relative_time(now - 86399, now), L"23h");
    EXPECT_EQ_W(ap::format_relative_time(now - 86400, now), L"1d");
    EXPECT_EQ_W(ap::format_relative_time(now - 7 * 86400, now), L"7d");

    // i18n variant: ZH and EN
    EXPECT_EQ_W(ap::format_relative_time_i18n(0, now, true), L"");
    EXPECT_EQ_W(ap::format_relative_time_i18n(0, now, false), L"");
    EXPECT_EQ_W(ap::format_relative_time_i18n(now + 50, now, true), L"\u521A\u521A");
    EXPECT_EQ_W(ap::format_relative_time_i18n(now + 50, now, false), L"now");
    EXPECT_EQ_W(ap::format_relative_time_i18n(now - 3, now, true), L"\u521A\u521A");
    EXPECT_EQ_W(ap::format_relative_time_i18n(now - 3, now, false), L"now");
    EXPECT_EQ_W(ap::format_relative_time_i18n(now - 12, now, true), L"12s");
    EXPECT_EQ_W(ap::format_relative_time_i18n(now - 12, now, false), L"12s");
    EXPECT_EQ_W(ap::format_relative_time_i18n(now - 180, now, false), L"3m");
    EXPECT_EQ_W(ap::format_relative_time_i18n(now - 7200, now, true), L"2h");
    EXPECT_EQ_W(ap::format_relative_time_i18n(now - 172800, now, false), L"2d");
}

void test_resolve_is_chinese() {
    EXPECT_TRUE(ap::resolve_is_chinese(1) == true);
    EXPECT_TRUE(ap::resolve_is_chinese(2) == false);
}

} // namespace

int main() {
    test_normalize_path();
    test_folder_basename();
    test_decode_file_uri();
    test_truncate_text();
    test_parse_iso8601_utc_epoch();
    test_format_pretty_model();
    test_format_relative_time();
    test_resolve_is_chinese();

    std::cout << "[test_parsers] Passed: " << g_passed << ", Failed: " << g_failed << "\n";
    return (g_failed == 0) ? 0 : 1;
}
