#pragma once

#include <cstdint>
#include <string>
#include <windows.h>

namespace ap {

struct sqlite3;
struct sqlite3_stmt;

constexpr int AP_SQLITE_OK = 0;
constexpr int AP_SQLITE_ROW = 100;
constexpr int AP_SQLITE_DONE = 101;
constexpr int AP_SQLITE_OPEN_READONLY = 0x00000001;
constexpr int AP_SQLITE_OPEN_URI = 0x00000040;

class SqliteApi {
public:
    using fn_open_v2 = int (*)(const char*, sqlite3**, int, const char*);
    using fn_close_v2 = int (*)(sqlite3*);
    using fn_busy_timeout = int (*)(sqlite3*, int);
    using fn_prepare_v2 = int (*)(sqlite3*, const char*, int, sqlite3_stmt**, const char**);
    using fn_step = int (*)(sqlite3_stmt*);
    using fn_finalize = int (*)(sqlite3_stmt*);
    using fn_column_text = const unsigned char* (*)(sqlite3_stmt*, int);
    using fn_column_blob = const void* (*)(sqlite3_stmt*, int);
    using fn_column_bytes = int (*)(sqlite3_stmt*, int);
    using fn_column_int64 = int64_t (*)(sqlite3_stmt*, int);
    using fn_column_type = int (*)(sqlite3_stmt*, int);

    static SqliteApi& instance() {
        static SqliteApi api;
        return api;
    }

    bool ready() const { return ready_; }

    fn_open_v2 open_v2 = nullptr;
    fn_close_v2 close_v2 = nullptr;
    fn_busy_timeout busy_timeout = nullptr;
    fn_prepare_v2 prepare_v2 = nullptr;
    fn_step step = nullptr;
    fn_finalize finalize = nullptr;
    fn_column_text column_text = nullptr;
    fn_column_blob column_blob = nullptr;
    fn_column_bytes column_bytes = nullptr;
    fn_column_int64 column_int64 = nullptr;
    fn_column_type column_type = nullptr;

private:
    SqliteApi() {
        mod_ = LoadLibraryW(L"winsqlite3.dll");
        if (!mod_) return;
        open_v2 = reinterpret_cast<fn_open_v2>(GetProcAddress(mod_, "sqlite3_open_v2"));
        close_v2 = reinterpret_cast<fn_close_v2>(GetProcAddress(mod_, "sqlite3_close_v2"));
        busy_timeout = reinterpret_cast<fn_busy_timeout>(GetProcAddress(mod_, "sqlite3_busy_timeout"));
        prepare_v2 = reinterpret_cast<fn_prepare_v2>(GetProcAddress(mod_, "sqlite3_prepare_v2"));
        step = reinterpret_cast<fn_step>(GetProcAddress(mod_, "sqlite3_step"));
        finalize = reinterpret_cast<fn_finalize>(GetProcAddress(mod_, "sqlite3_finalize"));
        column_text = reinterpret_cast<fn_column_text>(GetProcAddress(mod_, "sqlite3_column_text"));
        column_blob = reinterpret_cast<fn_column_blob>(GetProcAddress(mod_, "sqlite3_column_blob"));
        column_bytes = reinterpret_cast<fn_column_bytes>(GetProcAddress(mod_, "sqlite3_column_bytes"));
        column_int64 = reinterpret_cast<fn_column_int64>(GetProcAddress(mod_, "sqlite3_column_int64"));
        column_type = reinterpret_cast<fn_column_type>(GetProcAddress(mod_, "sqlite3_column_type"));
        ready_ = open_v2 && close_v2 && busy_timeout && prepare_v2 && step && finalize &&
                 column_text && column_blob && column_bytes && column_int64;
    }

    ~SqliteApi() {
        if (mod_) FreeLibrary(mod_);
    }

    HMODULE mod_ = nullptr;
    bool ready_ = false;
};

class SqliteDb {
public:
    SqliteDb() = default;
    ~SqliteDb() { close(); }

    SqliteDb(const SqliteDb&) = delete;
    SqliteDb& operator=(const SqliteDb&) = delete;

    bool open_readonly(const std::wstring& path) {
        close();
        auto& api = SqliteApi::instance();
        if (!api.ready()) return false;

        // Build UTF-8 file URI: file:///C:/path/to.db?mode=ro
        int len = WideCharToMultiByte(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), nullptr, 0, nullptr, nullptr);
        if (len <= 0) return false;
        std::string u8(static_cast<size_t>(len), '\0');
        WideCharToMultiByte(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), u8.data(), len, nullptr, nullptr);

        std::string uri = "file:///";
        uri.reserve(u8.size() + 24);
        for (unsigned char ch : u8) {
            if (ch == '\\') uri.push_back('/');
            else if (ch == '?') uri += "%3F";
            else if (ch == '#') uri += "%23";
            else if (ch == '%') uri += "%25";
            else uri.push_back(static_cast<char>(ch));
        }
        uri += "?mode=ro";

        int rc = api.open_v2(uri.c_str(), &db_, AP_SQLITE_OPEN_READONLY | AP_SQLITE_OPEN_URI, nullptr);
        if (rc != AP_SQLITE_OK || !db_) {
            close();
            return false;
        }
        api.busy_timeout(db_, 150);
        return true;
    }

    void close() {
        if (db_) {
            SqliteApi::instance().close_v2(db_);
            db_ = nullptr;
        }
    }

    sqlite3* raw() const { return db_; }
    explicit operator bool() const { return db_ != nullptr; }

private:
    sqlite3* db_ = nullptr;
};

class SqliteStmt {
public:
    SqliteStmt(sqlite3* db, const char* sql) {
        if (db && SqliteApi::instance().ready()) {
            if (SqliteApi::instance().prepare_v2(db, sql, -1, &stmt_, nullptr) != AP_SQLITE_OK) {
                stmt_ = nullptr;
            }
        }
    }

    ~SqliteStmt() {
        if (stmt_) SqliteApi::instance().finalize(stmt_);
    }

    SqliteStmt(const SqliteStmt&) = delete;
    SqliteStmt& operator=(const SqliteStmt&) = delete;

    bool step_row() {
        if (!stmt_) return false;
        return SqliteApi::instance().step(stmt_) == AP_SQLITE_ROW;
    }

    std::string col_text(int idx) const {
        if (!stmt_) return {};
        const unsigned char* p = SqliteApi::instance().column_text(stmt_, idx);
        return p ? std::string(reinterpret_cast<const char*>(p)) : std::string{};
    }

    std::string col_blob(int idx) const {
        if (!stmt_) return {};
        const void* p = SqliteApi::instance().column_blob(stmt_, idx);
        int n = SqliteApi::instance().column_bytes(stmt_, idx);
        if (!p || n <= 0) return {};
        return std::string(static_cast<const char*>(p), static_cast<size_t>(n));
    }

    int64_t col_int64(int idx) const {
        if (!stmt_) return 0;
        return SqliteApi::instance().column_int64(stmt_, idx);
    }

    explicit operator bool() const { return stmt_ != nullptr; }

private:
    sqlite3_stmt* stmt_ = nullptr;
};

} // namespace ap
