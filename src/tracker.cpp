#include "tracker.hpp"
#include "i18n.hpp"
#include "sqlite_dyn.hpp"

#include <algorithm>
#include <cwctype>
#include <fstream>
#include <unordered_map>
#include <unordered_set>

namespace ap {

namespace {

std::wstring lower_norm_path(const std::wstring& p) {
    std::wstring n = normalize_path(p);
    for (wchar_t& c : n) c = static_cast<wchar_t>(std::towlower(c));
    return n;
}

// Extract first URI from JSON string array like ["file:///F:/project/foo"]
std::wstring extract_first_workspace_uri(const std::string& jsonArr) {
    size_t pos = jsonArr.find("file://");
    if (pos == std::string::npos) return {};
    size_t end = jsonArr.find('"', pos);
    if (end == std::string::npos) return {};
    return decode_file_uri(jsonArr.substr(pos, end - pos));
}

// Decode simple JSON string value (handles basic \" and \\ escapes)
std::string extract_json_str_unescaped(const std::string_view& line, const char* key) {
    std::string pat = std::string("\"") + key + "\":\"";
    size_t pos = line.find(pat);
    if (pos == std::string_view::npos) return {};
    pos += pat.size();
    std::string res;
    res.reserve(64);
    for (size_t i = pos; i < line.size() && res.size() < 240; ++i) {
        char c = line[i];
        if (c == '\\' && i + 1 < line.size()) {
            char nx = line[++i];
            if (nx == 'n' || nx == 'r' || nx == 't') res.push_back(' ');
            else res.push_back(nx);
        } else if (c == '"') {
            break;
        } else {
            res.push_back(c);
        }
    }
    return res;
}

struct CodexIndexName {
    std::wstring name;
    int64_t updatedEpoch = 0;
};

// Read ~/.codex/session_index.jsonl (written synchronously on `/rename` before state_*.sqlite flushes)
std::unordered_map<std::string, CodexIndexName> read_codex_session_index_names(const std::wstring& codexRoot) {
    std::unordered_map<std::string, CodexIndexName> out;
    std::wstring path = codexRoot + L"\\session_index.jsonl";
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return out;

    LARGE_INTEGER fsz{};
    std::string buf;
    if (GetFileSizeEx(hFile, &fsz) && fsz.QuadPart > 0) {
        constexpr int64_t MAX_READ = 256 * 1024;
        int64_t startOff = (fsz.QuadPart > MAX_READ) ? (fsz.QuadPart - MAX_READ) : 0;
        LARGE_INTEGER li{};
        li.QuadPart = startOff;
        if (SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN)) {
            DWORD toRead = static_cast<DWORD>(fsz.QuadPart - startOff);
            buf.resize(toRead);
            DWORD got = 0;
            if (ReadFile(hFile, buf.data(), toRead, &got, nullptr)) {
                buf.resize(got);
            } else {
                buf.clear();
            }
        }
    }
    CloseHandle(hFile);

    size_t pos = 0;
    while (pos < buf.size()) {
        size_t nl = buf.find('\n', pos);
        size_t end = (nl == std::string::npos) ? buf.size() : nl;
        size_t len = end - pos;
        if (len > 0 && buf[pos + len - 1] == '\r') --len;
        if (len >= 16) {
            std::string_view ln(buf.data() + pos, len);
            std::string id = extract_json_str_unescaped(ln, "id");
            std::string tname = extract_json_str_unescaped(ln, "thread_name");
            if (!id.empty() && !tname.empty()) {
                std::string upd = extract_json_str_unescaped(ln, "updated_at");
                int64_t ep = parse_iso8601_utc_epoch(upd);
                out[id] = {utf8_to_wide(tname), ep};
            }
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return out;
}

// Extract simple JSON string value for key like "parent_thread_id":"..."
std::string extract_json_str_field(const std::string& json, const char* key) {
    std::string pat = std::string("\"") + key + "\":\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return {};
    pos += pat.size();
    size_t end = json.find('"', pos);
    if (end == std::string::npos) return {};
    return json.substr(pos, end - pos);
}

// Extract a non-negative integer JSON field value by key (returns -1 if absent/invalid)
int64_t extract_json_int64_field(std::string_view json, const char* key) {
    std::string pat = std::string("\"") + key + "\":";
    size_t pos = json.find(pat);
    if (pos == std::string_view::npos) return -1;
    pos += pat.size();
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    if (pos >= json.size() || json[pos] < '0' || json[pos] > '9') return -1;
    int64_t val = 0;
    while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9') {
        int d = json[pos] - '0';
        if (val > (INT64_MAX - d) / 10) return -1;
        val = val * 10 + d;
        ++pos;
    }
    return val;
}

// Extract a JSON object slice for a given key (e.g. "total_token_usage":{...})
std::string_view extract_json_object_slice(std::string_view json, const char* key) {
    std::string pat = std::string("\"") + key + "\":";
    size_t pos = json.find(pat);
    if (pos == std::string_view::npos) return {};
    pos += pat.size();
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    if (pos >= json.size() || json[pos] != '{') return {};
    size_t start = pos;
    int depth = 0;
    bool inStr = false;
    bool esc = false;
    for (size_t i = start; i < json.size(); ++i) {
        char c = json[i];
        if (inStr) {
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') inStr = false;
        } else {
            if (c == '"') inStr = true;
            else if (c == '{') ++depth;
            else if (c == '}') {
                --depth;
                if (depth == 0) return json.substr(start, i - start + 1);
            }
        }
    }
    return {};
}

int64_t sum_usage_tokens(std::string_view usageObj) {
    if (usageObj.empty()) return 0;
    int64_t tot = extract_json_int64_field(usageObj, "total_tokens");
    if (tot > 0) return tot;
    int64_t inp = extract_json_int64_field(usageObj, "input_tokens");
    int64_t out = extract_json_int64_field(usageObj, "output_tokens");
    int64_t cacheRead = extract_json_int64_field(usageObj, "cache_read_input_tokens");
    int64_t cacheCreate = extract_json_int64_field(usageObj, "cache_creation_input_tokens");
    int64_t sum = (inp > 0 ? inp : 0) + (out > 0 ? out : 0) +
                  (cacheRead > 0 ? cacheRead : 0) + (cacheCreate > 0 ? cacheCreate : 0);
    return sum > 0 ? sum : 0;
}

struct CodexTailState {
    TaskStatus status = TaskStatus::Idle;
    std::wstring actionHint;
    int64_t mtimeEpoch = 0;
    int64_t totalTokens = 0;
    int contextUsedPct = -1;
    bool valid = false;
};

CodexTailState inspect_codex_rollout_tail(const std::wstring& rolloutPath, int64_t dbUpdatedAt, int64_t nowSec, bool zh) {
    CodexTailState res;
    std::wstring cleanPath = normalize_path(rolloutPath);
    int64_t fileMtime = get_file_mtime_epoch(cleanPath);
    res.mtimeEpoch = std::max(fileMtime, dbUpdatedAt);
    if (res.mtimeEpoch <= 0) return res;

    // Open with Win32 CreateFileW + FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE
    HANDLE hFile = CreateFileW(cleanPath.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return res;

    LARGE_INTEGER fsz{};
    std::string tailBuf;
    if (GetFileSizeEx(hFile, &fsz) && fsz.QuadPart > 0) {
        constexpr int64_t MAX_TAIL = 48 * 1024;
        int64_t startOff = (fsz.QuadPart > MAX_TAIL) ? (fsz.QuadPart - MAX_TAIL) : 0;
        LARGE_INTEGER li{};
        li.QuadPart = startOff;
        if (SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN)) {
            DWORD toRead = static_cast<DWORD>(fsz.QuadPart - startOff);
            tailBuf.resize(toRead);
            DWORD got = 0;
            if (ReadFile(hFile, tailBuf.data(), toRead, &got, nullptr)) {
                tailBuf.resize(got);
            } else {
                tailBuf.clear();
            }
        }
    }
    CloseHandle(hFile);

    if (tailBuf.empty()) return res;
    res.valid = true;

    // Split into lines and scan backwards from the end
    std::vector<std::string_view> lines;
    size_t pos = 0;
    while (pos < tailBuf.size()) {
        size_t nl = tailBuf.find('\n', pos);
        if (nl == std::string::npos) {
            if (pos < tailBuf.size()) lines.emplace_back(tailBuf.data() + pos, tailBuf.size() - pos);
            break;
        }
        if (nl > pos) {
            size_t len = nl - pos;
            if (len > 0 && tailBuf[pos + len - 1] == '\r') --len;
            if (len > 0) lines.emplace_back(tailBuf.data() + pos, len);
        }
        pos = nl + 1;
    }

    // Use the fresher of SQLite updated_at and file mtime (Windows delays mtime flush on open handles)
    int64_t ageSec = std::max<int64_t>(0, nowSec - res.mtimeEpoch);
    bool decided = false;
    int64_t ctxWin = 0;
    int64_t ctxUsed = 0;

    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        std::string_view ln = *it;
        if (ln.size() < 10) continue;

        auto has = [&](const char* needle) {
            return ln.find(needle) != std::string_view::npos;
        };

        // Lightweight token / context extraction from tail (never reads full file)
        if (res.totalTokens == 0 || ctxWin <= 0 || ctxUsed <= 0) {
            if (has("token_usage") || has("total_tokens") || has("model_context_window") ||
                has("input_tokens") || has("output_tokens")) {
                std::string_view totalObj = extract_json_object_slice(ln, "total_token_usage");
                std::string_view lastObj = extract_json_object_slice(ln, "last_token_usage");
                if (res.totalTokens == 0) {
                    int64_t t = sum_usage_tokens(totalObj);
                    if (t == 0) t = sum_usage_tokens(lastObj);
                    if (t == 0) {
                        int64_t directTot = extract_json_int64_field(ln, "total_tokens");
                        if (directTot > 0) t = directTot;
                        else t = sum_usage_tokens(ln);
                    }
                    if (t > 0) res.totalTokens = t;
                }
                if (ctxWin <= 0) {
                    int64_t w = extract_json_int64_field(ln, "model_context_window");
                    if (w > 0) ctxWin = w;
                }
                if (ctxUsed <= 0) {
                    int64_t u = sum_usage_tokens(lastObj);
                    if (u <= 0) u = sum_usage_tokens(extract_json_object_slice(ln, "usage"));
                    if (u > 0) ctxUsed = u;
                }
            }
        }

        if (decided) {
            if (res.totalTokens > 0 && ctxWin > 0 && ctxUsed > 0) break;
            continue;
        }

        // 1. Explicit approval / user input waiting events (true WAITING)
        if (has("\"exec_approval_request\"") || has("\"apply_patch_approval_request\"") ||
            has("\"request_user_input\"") || has("\"approval_request\"") ||
            has("\"elicitation_request\"")) {
            res.status = TaskStatus::Waiting;
            res.actionHint = tr(zh, L"等待审批", L"Approval needed");
            decided = true;
            continue;
        }

        // 2. Explicit turn completion / abort
        if (has("\"task_complete\"") || has("\"turn_complete\"") || has("\"turn_aborted\"")) {
            res.status = TaskStatus::Idle;
            res.actionHint = tr(zh, L"回合完成", L"Turn done");
            decided = true;
            continue;
        }

        // 3. Active work events (open turn with no task_complete after it)
        if (has("\"custom_tool_call\"") || has("\"function_call\"") || has("\"exec_command_begin\"")) {
            if (ageSec <= 600) {
                res.status = TaskStatus::Running;
                res.actionHint = tr(zh, L"调用工具", L"Running tool");
            } else {
                res.status = TaskStatus::Idle;
                res.actionHint = tr(zh, L"工具暂停", L"Tool paused");
            }
            decided = true;
            continue;
        }
        if (has("\"custom_tool_call_output\"") || has("\"function_call_output\"")) {
            if (ageSec <= 600) {
                res.status = TaskStatus::Running;
                res.actionHint = tr(zh, L"处理结果", L"Processing");
            } else {
                res.status = TaskStatus::Idle;
                res.actionHint = tr(zh, L"空闲", L"Idle");
            }
            decided = true;
            continue;
        }
        if (has("\"reasoning\"") || has("\"agent_reasoning\"") || has("\"task_started\"") || has("\"turn_started\"")) {
            if (ageSec <= 600) {
                res.status = TaskStatus::Running;
                res.actionHint = tr(zh, L"思考中", L"Thinking");
            } else {
                res.status = TaskStatus::Idle;
                res.actionHint = tr(zh, L"空闲", L"Idle");
            }
            decided = true;
            continue;
        }
        if (has("\"role\":\"assistant\"") && has("\"response_item\"")) {
            bool isCommentary = has("\"phase\":\"commentary\"") || has("\"phase\": \"commentary\"");
            bool isFinalAnswer = has("\"phase\":\"final_answer\"") || has("\"phase\": \"final_answer\"");
            if (isCommentary) {
                // Mid-turn progress message: turn is still open until task_complete / turn_complete / turn_aborted
                if (ageSec <= 600) {
                    res.status = TaskStatus::Running;
                    res.actionHint = tr(zh, L"执行中", L"Working");
                } else {
                    res.status = TaskStatus::Idle;
                    res.actionHint = tr(zh, L"空闲", L"Idle");
                }
            } else if (isFinalAnswer) {
                if (ageSec <= 15) {
                    res.status = TaskStatus::Running;
                    res.actionHint = tr(zh, L"输出回复", L"Responding");
                } else {
                    res.status = TaskStatus::Idle;
                    res.actionHint = tr(zh, L"待回复", L"Ready");
                }
            } else {
                // Older Codex format without phase field: open turn may still be thinking/editing
                if (ageSec <= 120) {
                    res.status = TaskStatus::Running;
                    res.actionHint = tr(zh, L"输出回复", L"Responding");
                } else {
                    res.status = TaskStatus::Idle;
                    res.actionHint = tr(zh, L"待回复", L"Ready");
                }
            }
            decided = true;
            continue;
        }
    }

    if (ctxWin > 0 && ctxUsed > 0) {
        int64_t pct = (ctxUsed * 100) / ctxWin;
        res.contextUsedPct = static_cast<int>(std::clamp<int64_t>(pct, 0, 100));
    }

    if (!decided) {
        if (ageSec <= 30) {
            res.status = TaskStatus::Running;
            res.actionHint = tr(zh, L"执行中", L"Working");
        } else {
            res.status = TaskStatus::Idle;
            res.actionHint = tr(zh, L"空闲", L"Idle");
        }
    }
    return res;
}

// Minimal read-only protobuf wire parser for Antigravity gen_metadata (field 1 -> field 21 / 19)
std::string_view pb_find_bytes(std::string_view buf, uint32_t targetField) {
    size_t i = 0;
    auto readVarint = [&](uint64_t& val) -> bool {
        val = 0;
        int shift = 0;
        while (i < buf.size() && shift < 64) {
            unsigned char b = static_cast<unsigned char>(buf[i++]);
            val |= static_cast<uint64_t>(b & 0x7F) << shift;
            if ((b & 0x80) == 0) return true;
            shift += 7;
        }
        return false;
    };
    while (i < buf.size()) {
        uint64_t tag = 0;
        if (!readVarint(tag) || tag == 0) break;
        uint32_t field = static_cast<uint32_t>(tag >> 3);
        uint32_t wire = static_cast<uint32_t>(tag & 0x7);
        if (wire == 0) {
            uint64_t dummy = 0;
            if (!readVarint(dummy)) break;
        } else if (wire == 1) {
            if (i + 8 > buf.size()) break;
            i += 8;
        } else if (wire == 2) {
            uint64_t len = 0;
            if (!readVarint(len) || i + len > buf.size()) break;
            std::string_view slice = buf.substr(i, static_cast<size_t>(len));
            i += static_cast<size_t>(len);
            if (field == targetField) return slice;
        } else if (wire == 5) {
            if (i + 4 > buf.size()) break;
            i += 4;
        } else {
            break;
        }
    }
    return {};
}

// Peek latest model (from gen_metadata) + latest step action (from steps) in an Antigravity conversation .db
void peek_agy_db_meta(const std::wstring& dbPath, bool needStepAction, bool zh,
                      std::wstring& modelOut, std::wstring& actionOut, int& stepStatusOut) {
    stepStatusOut = 0;
    SqliteDb db;
    if (!db.open_readonly(dbPath)) return;

    // 1. Model + effort from gen_metadata protobuf (field 1 -> field 21 or 19)
    {
        SqliteStmt gstmt(db.raw(),
            "SELECT data FROM gen_metadata WHERE length(data) BETWEEN 1 AND 1048576 ORDER BY idx DESC LIMIT 1");
        if (gstmt && gstmt.step_row()) {
            std::string raw = gstmt.col_blob(0);
            if (!raw.empty()) {
                std::string_view data = pb_find_bytes(raw, 1);
                if (!data.empty()) {
                    std::string_view label = pb_find_bytes(data, 21);
                    if (label.empty()) label = pb_find_bytes(data, 19);
                    if (!label.empty() && label.size() <= 96) {
                        std::string s(label);
                        modelOut = format_pretty_model(utf8_to_wide(s));
                    }
                }
            }
        }
    }

    // 2. Live step action hint
    if (needStepAction) {
        SqliteStmt stmt(db.raw(), "SELECT idx, step_type, status FROM steps ORDER BY idx DESC LIMIT 1");
        if (stmt && stmt.step_row()) {
            int64_t stype = stmt.col_int64(1);
            int64_t st = stmt.col_int64(2);
            stepStatusOut = static_cast<int>(st);
            if (st == 9) actionOut = tr(zh, L"等待确认", L"Waiting");
            else if (st == 2 || st == 8 || st == 1) {
                if (stype == 15) actionOut = tr(zh, L"生成回复", L"Responding");
                else if (stype == 14) actionOut = tr(zh, L"接收输入", L"Reading input");
                else actionOut = tr(zh, L"调用工具", L"Running tool");
            } else if (st == 3) actionOut = tr(zh, L"已完成", L"Done");
            else if (st == 7) actionOut = tr(zh, L"步骤异常", L"Error");
            else actionOut = tr(zh, L"空闲", L"Idle");
        }
    }
}

} // namespace

AgentTracker::AgentTracker() {
    homeDir_ = get_user_home_dir();
    agyRoot_ = homeDir_ + L"\\.gemini\\antigravity-cli";
    codexRoot_ = homeDir_ + L"\\.codex";
    claudeRoot_ = homeDir_ + L"\\.claude";
}

PollSnapshot AgentTracker::poll(const AppConfig& cfg) {
    PollSnapshot snap;
    snap.polledAt = now_epoch_sec();

    ProcessScanner ps;
    ps.scan();

    poll_antigravity(cfg, ps, snap.polledAt, snap.tasks);
    poll_codex(cfg, ps, snap.polledAt, snap.tasks);
    poll_claude(cfg, ps, snap.polledAt, snap.tasks);

    // Track continuous run duration, completed burst duration, and stall awareness across polls
    const int64_t stallThresholdSec = std::max<int64_t>(30, cfg.stallThresholdSec);
    std::unordered_set<std::wstring> seenTaskIds;
    for (auto& t : snap.tasks) {
        seenTaskIds.insert(t.id);
        auto prevIt = prevStatus_.find(t.id);
        bool wasRunning = (prevIt != prevStatus_.end() && prevIt->second == TaskStatus::Running);

        if (t.status == TaskStatus::Running) {
            if (!wasRunning) {
                // Starting a new Running burst: clear previous completed burst duration
                lastRunDuration_.erase(t.id);
            }
            auto it = runStartEpoch_.find(t.id);
            if (it == runStartEpoch_.end()) {
                // First time observed Running: initialize start timestamp
                int64_t startTs = (t.updatedEpochSec > 0 && snap.polledAt - t.updatedEpochSec <= 90)
                                ? t.updatedEpochSec : snap.polledAt;
                runStartEpoch_[t.id] = startTs;
                t.runStartEpochSec = startTs;
            } else {
                t.runStartEpochSec = it->second;
            }
            // Compute latest activity across parent + any subagents/swarm workers.
            int64_t effectiveActivity = t.updatedEpochSec;
            for (const auto& sub : t.subagents) {
                if (sub.updatedEpochSec > effectiveActivity) {
                    effectiveActivity = sub.updatedEpochSec;
                }
            }
            if (effectiveActivity > t.updatedEpochSec) {
                t.updatedEpochSec = effectiveActivity;
            }
            // Active subagents/swarm waves legitimately keep the parent quiet for longer bursts,
            // so grant a wider stall window while any subagent is actively running or waiting.
            const int64_t effectiveStallThreshold = (t.subagentCount > 0)
                ? std::max<int64_t>(stallThresholdSec * 3, 900)
                : stallThresholdSec;
            // If Running with zero file/step/subagent updates for >= effectiveStallThreshold, flag as stalled
            if (effectiveActivity > 0 && (snap.polledAt - effectiveActivity) >= effectiveStallThreshold) {
                t.maybeStalled = true;
            }
        } else {
            if (wasRunning) {
                auto startIt = runStartEpoch_.find(t.id);
                if (startIt != runStartEpoch_.end() && startIt->second > 0) {
                    int64_t dur = std::max<int64_t>(1, snap.polledAt - startIt->second);
                    lastRunDuration_[t.id] = dur;
                }
                runStartEpoch_.erase(t.id);
            }
            auto durIt = lastRunDuration_.find(t.id);
            if (durIt != lastRunDuration_.end()) {
                t.lastRunDurationSec = durIt->second;
            }
        }
        prevStatus_[t.id] = t.status;
    }
    for (auto it = runStartEpoch_.begin(); it != runStartEpoch_.end(); ) {
        if (seenTaskIds.find(it->first) == seenTaskIds.end()) it = runStartEpoch_.erase(it);
        else ++it;
    }
    for (auto it = prevStatus_.begin(); it != prevStatus_.end(); ) {
        if (seenTaskIds.find(it->first) == seenTaskIds.end()) it = prevStatus_.erase(it);
        else ++it;
    }
    for (auto it = lastRunDuration_.begin(); it != lastRunDuration_.end(); ) {
        if (seenTaskIds.find(it->first) == seenTaskIds.end()) it = lastRunDuration_.erase(it);
        else ++it;
    }

    // Assign stable fallback ordering for tasks without a live CLI process (e.g. VSCode / RecentDone)
    for (auto& t : snap.tasks) {
        if (t.launchTime == 0) {
            auto it = firstSeenSeq_.find(t.id);
            if (it == firstSeenSeq_.end()) {
                uint64_t seq = nextFirstSeenSeq_++;
                firstSeenSeq_[t.id] = seq;
                t.launchTime = 0x8000000000000000ULL + seq;
            } else {
                t.launchTime = 0x8000000000000000ULL + it->second;
            }
        }
    }

    // Stable default sort: Live sessions in exact terminal/CMD opening order (launchTime ascending),
    // never jumping around when status changes between Running / Idle / Waiting!
    // Closed RecentDone items (if enabled) sit quietly at the bottom.
    std::sort(snap.tasks.begin(), snap.tasks.end(), [](const AgentTask& a, const AgentTask& b) {
        bool aRecent = (a.status == TaskStatus::RecentDone);
        bool bRecent = (b.status == TaskStatus::RecentDone);
        if (aRecent != bRecent) return !aRecent;
        if (a.launchTime != b.launchTime) return a.launchTime < b.launchTime;
        return a.id < b.id;
    });

    for (const auto& t : snap.tasks) {
        if (t.status == TaskStatus::Waiting) ++snap.waitingCount;
        else if (t.status == TaskStatus::Running) ++snap.runningCount;
        else ++snap.idleCount;
    }

    return snap;
}

void AgentTracker::poll_antigravity(const AppConfig& cfg, const ProcessScanner& ps,
                                    int64_t nowSec, std::vector<AgentTask>& out) {
    const bool zh = resolve_is_chinese(cfg.langMode);
    // Collect live agy.exe processes grouped by normalized CWD
    std::vector<const LiveCliProcess*> liveAgy;
    std::vector<bool> usedLive;
    for (const auto& lp : ps.cli_processes()) {
        if (lp.kind == AgentKind::Antigravity) {
            liveAgy.push_back(&lp);
            usedLive.push_back(false);
        }
    }

    auto matchLiveProcess = [&](const std::wstring& wsPath, size_t& matchedIdx) -> const LiveCliProcess* {
        std::wstring wsLow = lower_norm_path(wsPath);
        // Pass 1: exact CWD match
        for (size_t i = 0; i < liveAgy.size(); ++i) {
            if (!usedLive[i] && !wsLow.empty() && lower_norm_path(liveAgy[i]->cwd) == wsLow) {
                matchedIdx = i;
                return liveAgy[i];
            }
        }
        return nullptr;
    };

    std::wstring sumDbPath = agyRoot_ + L"\\conversation_summaries.db";
    SqliteDb db;
    std::unordered_map<std::string, std::vector<SubagentInfo>> childSubagents;

    if (db.open_readonly(sumDbPath)) {
        // Collect recent child subagents per parent conversation (both running & recently completed)
        {
            SqliteStmt cstmt(db.raw(),
                "SELECT parent_conversation_id, title, agent_name, preview, status, "
                "has_waiting_steps, last_modified_time, not_fully_idle, conversation_id "
                "FROM conversation_summaries "
                "WHERE parent_conversation_id != '' AND killed = 0 "
                "ORDER BY last_modified_time DESC LIMIT 120");
            while (cstmt && cstmt.step_row()) {
                std::string p = cstmt.col_text(0);
                if (p.empty()) continue;
                int64_t cmtime = parse_iso8601_utc_epoch(cstmt.col_text(6));
                std::string cidUtf8 = cstmt.col_text(8);
                if (!cidUtf8.empty()) {
                    std::wstring cid = utf8_to_wide(cidUtf8);
                    std::wstring childDb = agyRoot_ + L"\\conversations\\" + cid + L".db";
                    int64_t childDbMtime = std::max(get_file_mtime_epoch(childDb),
                                                    get_file_mtime_epoch(childDb + L"-wal"));
                    int64_t childLockMtime = get_file_mtime_epoch(agyRoot_ + L"\\presence\\" + cid + L".lock");
                    cmtime = std::max({cmtime, childDbMtime, childLockMtime});
                }
                if (nowSec - cmtime > 1800) continue; // Recent 30 minutes

                std::wstring nm = utf8_to_wide(cstmt.col_text(2));
                if (nm.empty()) nm = utf8_to_wide(cstmt.col_text(1));
                if (nm.empty()) nm = truncate_text(utf8_to_wide(cstmt.col_text(3)), 18);
                if (nm.empty()) nm = L"subagent";

                std::string cst = cstmt.col_text(4);
                bool cWait = (cstmt.col_int64(5) != 0) && (nowSec - cmtime <= 1800);
                bool cNotIdle = (cstmt.col_int64(7) != 0);
                // Allow up to 15 min for long-running subagent commands/tests
                bool cRun = (cst == "CASCADE_RUN_STATUS_RUNNING" || cNotIdle) && (nowSec - cmtime <= 900);

                SubagentInfo si;
                si.name = truncate_text(nm, 20);
                si.running = cRun;
                si.waiting = cWait;
                si.updatedEpochSec = cmtime;
                childSubagents[p].push_back(std::move(si));
            }
        }

        SqliteStmt stmt(db.raw(),
            "SELECT conversation_id, title, preview, step_count, last_modified_time, "
            "workspace_uris, status, not_fully_idle, has_waiting_steps "
            "FROM conversation_summaries "
            "WHERE parent_conversation_id = '' AND killed = 0 "
            "ORDER BY last_modified_time DESC LIMIT 25");

        constexpr int64_t RECENT_WINDOW_SEC = 30 * 60; // 30 minutes

        while (stmt && stmt.step_row()) {
            std::string idUtf8 = stmt.col_text(0);
            std::wstring id = utf8_to_wide(idUtf8);
            std::wstring title = utf8_to_wide(stmt.col_text(1));
            std::wstring preview = utf8_to_wide(stmt.col_text(2));
            int stepCount = static_cast<int>(stmt.col_int64(3));
            int64_t mtimeEpoch = parse_iso8601_utc_epoch(stmt.col_text(4));
            std::wstring wsPath = extract_first_workspace_uri(stmt.col_text(5));
            std::string statusStr = stmt.col_text(6);
            int notIdle = static_cast<int>(stmt.col_int64(7));
            int hasWaiting = static_cast<int>(stmt.col_int64(8));

            // Check actual .db / .db-wal / presence .lock file mtimes for fresh real-time signal
            std::wstring convDb = agyRoot_ + L"\\conversations\\" + id + L".db";
            int64_t dbMtime = std::max(get_file_mtime_epoch(convDb),
                                       get_file_mtime_epoch(convDb + L"-wal"));
            int64_t lockMtime = get_file_mtime_epoch(agyRoot_ + L"\\presence\\" + id + L".lock");
            int64_t latestEpoch = std::max({mtimeEpoch, dbMtime, lockMtime});
            int64_t ageSec = nowSec - latestEpoch;

            size_t liveIdx = 0;
            const LiveCliProcess* matchedProc = matchLiveProcess(wsPath, liveIdx);
            bool isRecent = (ageSec >= -60 && ageSec <= RECENT_WINDOW_SEC);

            // Guard against days-old crashed sessions stuck in RUNNING in SQLite
            bool dbSaysRunning = (statusStr == "CASCADE_RUN_STATUS_RUNNING");
            bool genuinelyFresh = (ageSec <= 240); // Updated within last 4 minutes
            bool activeRunning = (dbSaysRunning && genuinelyFresh) ||
                                 (dbSaysRunning && matchedProc != nullptr && ageSec <= 1800) ||
                                 (notIdle != 0 && ageSec <= 60 && matchedProc != nullptr);
            bool activeWaiting = (hasWaiting != 0) && (ageSec <= 3600 || matchedProc != nullptr);

            // When showRecent is OFF (default), only track live open agy.exe windows
            // so closing a terminal tab immediately removes its card within 1.5s.
            if (matchedProc == nullptr) {
                if (!cfg.showRecent || !isRecent) continue;
            }

            if (matchedProc) {
                usedLive[liveIdx] = true;
            }

            AgentTask t;
            t.kind = AgentKind::Antigravity;
            t.id = id;
            t.workspacePath = wsPath;
            t.projectName = folder_basename(wsPath);
            t.gitBranch = read_git_branch(wsPath);
            t.summary = truncate_text(!title.empty() ? title : preview, 46);
            if (t.summary.empty()) t.summary = t.projectName;
            t.stepCount = stepCount;
            t.updatedEpochSec = latestEpoch;
            t.sourceLabel = L"CLI";
            bool anySubWaiting = false;
            if (childSubagents.count(idUtf8)) {
                t.subagents = childSubagents[idUtf8];
                std::sort(t.subagents.begin(), t.subagents.end(), [](const SubagentInfo& a, const SubagentInfo& b) {
                    int ra = a.waiting ? 0 : (a.running ? 1 : 2);
                    int rb = b.waiting ? 0 : (b.running ? 1 : 2);
                    if (ra != rb) return ra < rb;
                    return a.updatedEpochSec > b.updatedEpochSec;
                });
                t.totalSubagents = static_cast<int>(t.subagents.size());
                int act = 0;
                for (const auto& s : t.subagents) {
                    if (s.running || s.waiting) ++act;
                    if (s.waiting) anySubWaiting = true;
                    if (s.updatedEpochSec > t.updatedEpochSec) t.updatedEpochSec = s.updatedEpochSec;
                }
                t.subagentCount = act;
            }

            // Parent stays Running whenever any subagent is actively working (or not_fully_idle is set)
            if (activeWaiting || anySubWaiting) {
                t.status = TaskStatus::Waiting;
            } else if (activeRunning || t.subagentCount > 0 || (notIdle != 0 && matchedProc != nullptr && ageSec <= 900)) {
                t.status = TaskStatus::Running;
            } else if (matchedProc != nullptr) {
                t.status = TaskStatus::Idle;
            } else {
                t.status = TaskStatus::RecentDone;
            }

            // Read real model name + effort from gen_metadata (plus live step action)
            bool isActiveAgy = (t.status == TaskStatus::Running || t.status == TaskStatus::Waiting);
            int stepSt = 0;
            std::wstring agyModel, agyAction;
            peek_agy_db_meta(convDb, isActiveAgy, zh, agyModel, agyAction, stepSt);
            if (isActiveAgy && stepSt == 9) t.status = TaskStatus::Waiting;
            t.model = agyModel;

            std::wstring act = !agyAction.empty() ? agyAction
                             : (t.status == TaskStatus::Running ? tr(zh, L"执行中", L"Working")
                              : (t.status == TaskStatus::Waiting ? tr(zh, L"等待确认", L"Waiting") : tr(zh, L"空闲", L"Idle")));
            bool parentIdleWhileSubRuns = (t.subagentCount > 0) &&
                (act == L"已完成" || act == L"空闲" || act == L"Done" || act == L"Idle");

            if (parentIdleWhileSubRuns) {
                std::wstring subStr = (zh ? L"子代理运行 " : L"Subagents ") +
                    std::to_wstring(t.subagentCount) + L"/" + std::to_wstring(t.totalSubagents);
                t.detail = (stepCount > 0) ? (L"Step " + std::to_wstring(stepCount) + L" · " + subStr) : subStr;
            } else {
                t.detail = (stepCount > 0) ? (L"Step " + std::to_wstring(stepCount) + L" · " + act) : act;
                if (t.subagentCount > 0) {
                    t.detail += (zh ? L" · 子代理 " : L" · Sub ") + std::to_wstring(t.subagentCount) + L"/" + std::to_wstring(t.totalSubagents);
                } else if (t.totalSubagents > 0 && (nowSec - t.updatedEpochSec) <= 1800) {
                    t.detail += zh ? (L" · " + std::to_wstring(t.totalSubagents) + L"子代理完成")
                                   : (L" · " + std::to_wstring(t.totalSubagents) + L" subs done");
                }
            }

            if (matchedProc) {
                t.hasLiveProcess = true;
                t.cliPid = matchedProc->pid;
                t.launchTime = matchedProc->launchTime;
                t.targetHwnd = matchedProc->terminalHwnd;
                t.windowHint = matchedProc->windowHint;
            } else {
                // Fallback: look up terminal window by project folder title
                t.targetHwnd = ps.find_terminal_by_title(t.projectName, &t.windowHint);
            }

            out.push_back(std::move(t));
        }
    }

    // Any remaining live agy.exe processes that weren't matched to a recent DB conversation
    for (size_t i = 0; i < liveAgy.size(); ++i) {
        if (usedLive[i]) continue;
        const auto* lp = liveAgy[i];
        AgentTask t;
        t.kind = AgentKind::Antigravity;
        t.status = TaskStatus::Idle;
        t.id = L"agy-pid-" + std::to_wstring(lp->pid);
        t.workspacePath = lp->cwd;
        t.projectName = folder_basename(lp->cwd);
        t.gitBranch = read_git_branch(lp->cwd);
        t.summary = t.projectName;
        t.detail = tr(zh, L"等待输入", L"Ready");
        t.sourceLabel = L"CLI";
        t.updatedEpochSec = nowSec;
        t.hasLiveProcess = true;
        t.cliPid = lp->pid;
        t.launchTime = lp->launchTime;
        t.targetHwnd = lp->terminalHwnd;
        t.windowHint = lp->windowHint;
        out.push_back(std::move(t));
    }
}

void AgentTracker::poll_codex(const AppConfig& cfg, const ProcessScanner& ps,
                              int64_t nowSec, std::vector<AgentTask>& out) {
    const bool zh = resolve_is_chinese(cfg.langMode);
    // Collect live interactive codex.exe processes
    std::vector<const LiveCliProcess*> liveCodex;
    std::vector<bool> usedLive;
    std::unordered_set<DWORD> liveCodexPids;
    for (const auto& lp : ps.cli_processes()) {
        if (lp.kind == AgentKind::Codex) {
            liveCodex.push_back(&lp);
            usedLive.push_back(false);
            liveCodexPids.insert(lp.pid);
        }
    }
    // Prune dead PIDs from cache for long-uptime stability
    for (auto it = cachedTabTitleByPid_.begin(); it != cachedTabTitleByPid_.end(); ) {
        if (liveCodexPids.find(it->first) == liveCodexPids.end()) it = cachedTabTitleByPid_.erase(it);
        else ++it;
    }

    auto matchLiveProcess = [&](const std::wstring& cwd, size_t& matchedIdx) -> const LiveCliProcess* {
        std::wstring cwdLow = lower_norm_path(cwd);
        for (size_t i = 0; i < liveCodex.size(); ++i) {
            if (!usedLive[i] && !cwdLow.empty() && lower_norm_path(liveCodex[i]->cwd) == cwdLow) {
                matchedIdx = i;
                return liveCodex[i];
            }
        }
        return nullptr;
    };

    // Future-proof discovery: pick the newest ~/.codex/state_*.sqlite (supports state_5, state_6, etc.)
    std::wstring stateDbPath;
    int64_t newestStateMtime = -1;
    WIN32_FIND_DATAW fdState{};
    HANDLE hState = FindFirstFileW((codexRoot_ + L"\\state_*.sqlite").c_str(), &fdState);
    if (hState != INVALID_HANDLE_VALUE) {
        do {
            if (fdState.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring fn = fdState.cFileName;
            if (fn.size() <= 7 || fn.substr(fn.size() - 7) != L".sqlite") continue;
            int64_t mt = filetime_to_epoch_sec(fdState.ftLastWriteTime);
            if (mt > newestStateMtime) {
                newestStateMtime = mt;
                stateDbPath = codexRoot_ + L"\\" + fn;
            }
        } while (FindNextFileW(hState, &fdState));
        FindClose(hState);
    }
    if (stateDbPath.empty()) stateDbPath = codexRoot_ + L"\\state_5.sqlite";
    // Read synchronous /rename records from ~/.codex/session_index.jsonl (updates immediately before SQLite flushes)
    auto sessionIndexNames = read_codex_session_index_names(codexRoot_);
    SqliteDb db;
    if (db.open_readonly(stateDbPath)) {
        struct RawThread {
            std::string id;
            std::wstring name;
            std::wstring title;
            std::wstring cwd;
            std::wstring rolloutPath;
            std::wstring model;
            std::wstring reasoningEffort;
            std::wstring gitBranch;
            std::string source;
            int64_t updatedAt = 0;
        };

        std::vector<RawThread> topThreads;
        std::unordered_map<std::string, std::vector<SubagentInfo>> subagentsByParent;
        std::unordered_map<std::string, int64_t> parentNewestSubMtime;

        SqliteStmt stmt(db.raw(),
            "SELECT id, name, title, cwd, rollout_path, updated_at, model, reasoning_effort, git_branch, source "
            "FROM threads WHERE archived = 0 "
            "ORDER BY updated_at DESC LIMIT 60");

        while (stmt && stmt.step_row()) {
            RawThread r;
            r.id = stmt.col_text(0);
            r.name = utf8_to_wide(stmt.col_text(1));
            r.title = utf8_to_wide(stmt.col_text(2));
            r.cwd = normalize_path(utf8_to_wide(stmt.col_text(3)));
            r.rolloutPath = normalize_path(utf8_to_wide(stmt.col_text(4)));
            r.updatedAt = stmt.col_int64(5);
            r.model = utf8_to_wide(stmt.col_text(6));
            r.reasoningEffort = utf8_to_wide(stmt.col_text(7));
            r.gitBranch = utf8_to_wide(stmt.col_text(8));
            r.source = stmt.col_text(9);

            // Detect subagent threads and fold them into their parent thread with name + live status
            if (r.source.find("\"subagent\"") != std::string::npos) {
                std::string parentId = extract_json_str_field(r.source, "parent_thread_id");
                if (!parentId.empty()) {
                    int64_t subMtime = std::max(r.updatedAt, get_file_mtime_epoch(r.rolloutPath));
                    if (subMtime > parentNewestSubMtime[parentId]) {
                        parentNewestSubMtime[parentId] = subMtime;
                    }
                    if (nowSec - subMtime <= 1800) {
                        std::string apath = extract_json_str_field(r.source, "agent_path");
                        std::string nick = extract_json_str_field(r.source, "agent_nickname");
                        std::string role = extract_json_str_field(r.source, "agent_role");
                        std::string label;
                        if (!apath.empty()) {
                            size_t sl = apath.find_last_of('/');
                            label = (sl != std::string::npos && sl + 1 < apath.size()) ? apath.substr(sl + 1) : apath;
                        } else if (!nick.empty()) {
                            label = nick;
                        } else if (!role.empty()) {
                            label = role;
                        } else {
                            label = "subagent";
                        }

                        bool isRun = false;
                        bool isWait = false;
                        if (nowSec - subMtime <= 300) {
                            CodexTailState st = inspect_codex_rollout_tail(r.rolloutPath, r.updatedAt, nowSec, zh);
                            isWait = (st.status == TaskStatus::Waiting);
                            isRun = (st.status == TaskStatus::Running);
                        }

                        SubagentInfo si;
                        si.name = truncate_text(utf8_to_wide(label), 20);
                        si.running = isRun;
                        si.waiting = isWait;
                        si.updatedEpochSec = subMtime;
                        subagentsByParent[parentId].push_back(std::move(si));
                    }
                }
                continue;
            }
            topThreads.push_back(std::move(r));
        }

        constexpr int64_t RECENT_WINDOW_SEC = 30 * 60; // 30 minutes

        for (const auto& r : topThreads) {
            bool createdInVscode = (r.source == "vscode");

            // A live codex.exe CLI process can resume a thread originally created in VS Code!
            // Match live CLI by CWD first so we never split one resumed conversation into two cards.
            size_t liveIdx = 0;
            const LiveCliProcess* matchedProc = matchLiveProcess(r.cwd, liveIdx);
            bool isVscode = createdInVscode && (matchedProc == nullptr);
            if (isVscode && !cfg.includeVscode) continue;

            int64_t rolloutMtime = get_file_mtime_epoch(r.rolloutPath);
            int64_t subMtime = parentNewestSubMtime.count(r.id) ? parentNewestSubMtime[r.id] : 0;
            int64_t latestEpoch = std::max({r.updatedAt, rolloutMtime, subMtime});
            int64_t ageSec = nowSec - latestEpoch;

            int activeSubs = 0;
            int totalSubs = 0;
            if (subagentsByParent.count(r.id)) {
                totalSubs = static_cast<int>(subagentsByParent[r.id].size());
                for (const auto& si : subagentsByParent[r.id]) {
                    if (si.running || si.waiting) ++activeSubs;
                }
            }
            bool isRecent = (ageSec >= -60 && ageSec <= RECENT_WINDOW_SEC);

            // When showRecent is OFF (default), closed CLI tabs disappear immediately within 1.5s.
            // VS Code sessions (when enabled) are kept only while actively Running/Waiting (or recent if showRecent ON).
            if (matchedProc == nullptr) {
                if (isVscode) {
                    if (!cfg.includeVscode) continue;
                    if (!cfg.showRecent && activeSubs == 0 && ageSec > 180) continue;
                } else {
                    if (!cfg.showRecent || !isRecent) continue;
                }
            }

            // Inspect JSONL rollout tail (using fresher of SQLite updated_at & file mtime)
            CodexTailState tail = inspect_codex_rollout_tail(r.rolloutPath, r.updatedAt, nowSec, zh);
            if (tail.mtimeEpoch > latestEpoch) {
                latestEpoch = tail.mtimeEpoch;
                ageSec = nowSec - latestEpoch;
            }

            // Clean state priority:
            // 1. Explicit Waiting (approval/input request from parent or any subagent)
            // 2. Running (parent open turn OR any subagent actively running)
            // 3. Idle (live terminal waiting for next prompt) / RecentDone
            bool anySubWaiting = false;
            if (subagentsByParent.count(r.id)) {
                for (const auto& si : subagentsByParent[r.id]) {
                    if (si.waiting) { anySubWaiting = true; break; }
                }
            }

            TaskStatus st = tail.valid ? tail.status : TaskStatus::Idle;
            if (anySubWaiting) {
                st = TaskStatus::Waiting;
            } else if (activeSubs > 0 && st != TaskStatus::Waiting) {
                st = TaskStatus::Running;
            }
            if (st == TaskStatus::Idle && matchedProc == nullptr) {
                st = TaskStatus::RecentDone;
            }

            // If no live process matched and not actively running/waiting, hide when showRecent is OFF
            if (matchedProc == nullptr && !cfg.showRecent && st != TaskStatus::Running && st != TaskStatus::Waiting) {
                continue;
            }
            if (st == TaskStatus::RecentDone && !cfg.showRecent) continue;

            if (matchedProc) {
                usedLive[liveIdx] = true;
            }

            AgentTask t;
            t.kind = AgentKind::Codex;
            t.status = st;
            t.id = utf8_to_wide(r.id);
            t.workspacePath = r.cwd;
            t.projectName = folder_basename(r.cwd);
            t.gitBranch = read_git_branch(r.cwd);
            if (t.gitBranch.empty()) t.gitBranch = r.gitBranch;
            std::wstring bestName = r.name;
            auto idxIt = sessionIndexNames.find(r.id);
            if (idxIt != sessionIndexNames.end() && !idxIt->second.name.empty()) {
                if (bestName.empty() || idxIt->second.updatedEpoch >= r.updatedAt - 2) {
                    bestName = idxIt->second.name;
                }
            }
            t.summary = truncate_text(!bestName.empty() ? bestName : r.title, 46);
            if (t.summary.empty()) t.summary = t.projectName;
            t.model = format_pretty_model(r.model, r.reasoningEffort);
            t.sourceLabel = isVscode ? L"VSC" : L"CLI";
            t.updatedEpochSec = latestEpoch;
            t.totalTokens = tail.totalTokens;
            t.contextUsedPct = tail.contextUsedPct;
            t.subagentCount = activeSubs;
            t.totalSubagents = totalSubs;
            if (subagentsByParent.count(r.id)) {
                t.subagents = subagentsByParent[r.id];
                for (const auto& s : t.subagents) {
                    if (s.updatedEpochSec > t.updatedEpochSec) t.updatedEpochSec = s.updatedEpochSec;
                }
                std::sort(t.subagents.begin(), t.subagents.end(), [](const SubagentInfo& a, const SubagentInfo& b) {
                    int ra = a.waiting ? 0 : (a.running ? 1 : 2);
                    int rb = b.waiting ? 0 : (b.running ? 1 : 2);
                    if (ra != rb) return ra < rb;
                    return a.updatedEpochSec > b.updatedEpochSec;
                });
            }

            t.detail = !tail.actionHint.empty() ? tail.actionHint : tr(zh, L"空闲", L"Idle");
            bool parentIdleWhileSubRuns = (activeSubs > 0) &&
                (t.detail == L"回合完成" || t.detail == L"空闲" || t.detail == L"待回复" ||
                 t.detail == L"Turn done" || t.detail == L"Idle" || t.detail == L"Ready");
            if (parentIdleWhileSubRuns) {
                t.detail = (zh ? L"子代理运行 " : L"Subagents ") +
                           std::to_wstring(activeSubs) + L"/" + std::to_wstring(totalSubs);
            } else if (activeSubs > 0) {
                t.detail += (zh ? L" · 子代理 " : L" · Sub ") + std::to_wstring(activeSubs) + L"/" + std::to_wstring(totalSubs);
            } else if (totalSubs > 0) {
                t.detail += zh ? (L" · " + std::to_wstring(totalSubs) + L"子代理完成")
                               : (L" · " + std::to_wstring(totalSubs) + L" subs done");
            }

            if (matchedProc) {
                t.hasLiveProcess = true;
                t.cliPid = matchedProc->pid;
                t.launchTime = matchedProc->launchTime;
                t.targetHwnd = matchedProc->terminalHwnd;
                t.windowHint = matchedProc->windowHint;

                // NOTE: Never let a stale "[ ! ] Action Required" unfocused tab title override
                // an actively Running task (parent or subagent). Only show a calm "待回复" hint
                // when the task is truly Idle (not running).
                if (matchedProc->terminalHwnd && t.status == TaskStatus::Idle) {
                    int tidx = -1;
                    std::wstring tname;
                    if (ProcessScanner::find_matching_terminal_tab(
                            matchedProc->terminalHwnd, AgentKind::Codex, t.projectName, t.summary, tidx, tname)) {
                        if (tname.find(L"[ ! ]") != std::wstring::npos ||
                            tname.find(L"Action Required") != std::wstring::npos) {
                            t.detail = tr(zh, L"待回复", L"Ready");
                            if (totalSubs > 0) {
                                t.detail += zh ? (L" · " + std::to_wstring(totalSubs) + L"子代理完成")
                                               : (L" · " + std::to_wstring(totalSubs) + L" subs done");
                            }
                        }
                    }
                }
            } else if (isVscode) {
                t.targetHwnd = ps.find_vscode_window(t.projectName);
                t.windowHint = L"VSCode";
            } else {
                t.targetHwnd = ps.find_terminal_by_title(t.projectName, &t.windowHint);
            }

            out.push_back(std::move(t));
        }
    }

    // Any remaining live codex.exe CLI processes not matched to a recent thread yet
    // Recover real conversation title & "[ ! ] Action Required" waiting status from Windows Terminal tab
    for (size_t i = 0; i < liveCodex.size(); ++i) {
        if (usedLive[i]) continue;
        const auto* lp = liveCodex[i];
        AgentTask t;
        t.kind = AgentKind::Codex;
        t.status = TaskStatus::Idle;
        t.id = L"cdx-pid-" + std::to_wstring(lp->pid);
        t.workspacePath = lp->cwd;
        t.projectName = folder_basename(lp->cwd);
        t.gitBranch = read_git_branch(lp->cwd);
        t.detail = tr(zh, L"等待输入", L"Ready");
        t.sourceLabel = L"CLI";
        t.updatedEpochSec = nowSec;
        t.hasLiveProcess = true;
        t.cliPid = lp->pid;
        t.launchTime = lp->launchTime;
        t.targetHwnd = lp->terminalHwnd;
        t.windowHint = lp->windowHint;

        std::wstring recovered;
        bool tabActionRequired = false;
        if (lp->terminalHwnd) {
            int idx = -1;
            std::wstring tabName;
            if (ProcessScanner::find_matching_terminal_tab(
                    lp->terminalHwnd, AgentKind::Codex, t.projectName, L"", idx, tabName)) {
                // Handle "[ ! ] Action Required | <title> | <folder>" and "<title> | <folder>"
                size_t firstPipe = tabName.find(L" | ");
                size_t lastPipe = tabName.rfind(L" | ");
                if (tabName.find(L"[ ! ]") != std::wstring::npos ||
                    tabName.find(L"Action Required") != std::wstring::npos) {
                    tabActionRequired = true;
                }
                if (firstPipe != std::wstring::npos && lastPipe != std::wstring::npos && lastPipe > firstPipe) {
                    recovered = truncate_text(tabName.substr(firstPipe + 3, lastPipe - (firstPipe + 3)), 42);
                } else if (firstPipe != std::wstring::npos && firstPipe > 0) {
                    recovered = truncate_text(tabName.substr(0, firstPipe), 42);
                }
            }
        }
        if (!recovered.empty()) cachedTabTitleByPid_[lp->pid] = recovered;
        auto cit = cachedTabTitleByPid_.find(lp->pid);
        t.summary = (cit != cachedTabTitleByPid_.end() && !cit->second.empty())
            ? cit->second
            : (zh ? (L"交互终端就绪 (PID " + std::to_wstring(lp->pid) + L")")
                  : (L"Interactive CLI (PID " + std::to_wstring(lp->pid) + L")"));

        if (tabActionRequired) {
            t.status = TaskStatus::Waiting;
            t.detail = tr(zh, L"等待操作确认", L"Action required");
        }
        out.push_back(std::move(t));
    }
}

namespace {

// Encode Windows path to Claude Code project directory name: "F:\project\foo" -> "F--project-foo"
std::wstring encode_claude_project_dir(const std::wstring& cwd) {
    std::wstring norm = normalize_path(cwd);
    std::wstring out;
    out.reserve(norm.size());
    for (wchar_t c : norm) {
        if (c == L':' || c == L'\\' || c == L'/') out.push_back(L'-');
        else out.push_back(c);
    }
    return out;
}

struct ClaudeTailState {
    TaskStatus status = TaskStatus::Idle;
    std::wstring actionHint;
    std::wstring cwd;
    std::wstring model;
    std::wstring customTitle;
    std::wstring promptSummary;
    int64_t mtimeEpoch = 0;
    int64_t totalTokens = 0;
    int contextUsedPct = -1;
    bool valid = false;
};

ClaudeTailState inspect_claude_jsonl_tail(const std::wstring& path, int64_t nowSec, bool zh) {
    ClaudeTailState res;
    res.mtimeEpoch = get_file_mtime_epoch(path);
    if (res.mtimeEpoch <= 0) return res;

    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return res;

    LARGE_INTEGER fsz{};
    std::string tailBuf;
    if (GetFileSizeEx(hFile, &fsz) && fsz.QuadPart > 0) {
        constexpr int64_t MAX_TAIL = 48 * 1024;
        int64_t startOff = (fsz.QuadPart > MAX_TAIL) ? (fsz.QuadPart - MAX_TAIL) : 0;
        LARGE_INTEGER li{};
        li.QuadPart = startOff;
        if (SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN)) {
            DWORD toRead = static_cast<DWORD>(fsz.QuadPart - startOff);
            tailBuf.resize(toRead);
            DWORD got = 0;
            if (ReadFile(hFile, tailBuf.data(), toRead, &got, nullptr)) {
                tailBuf.resize(got);
            } else {
                tailBuf.clear();
            }
        }
    }
    CloseHandle(hFile);
    if (tailBuf.empty()) return res;
    res.valid = true;

    std::vector<std::string_view> lines;
    size_t pos = 0;
    while (pos < tailBuf.size()) {
        size_t nl = tailBuf.find('\n', pos);
        if (nl == std::string::npos) {
            if (pos < tailBuf.size()) lines.emplace_back(tailBuf.data() + pos, tailBuf.size() - pos);
            break;
        }
        if (nl > pos) {
            size_t len = nl - pos;
            if (len > 0 && tailBuf[pos + len - 1] == '\r') --len;
            if (len > 0) lines.emplace_back(tailBuf.data() + pos, len);
        }
        pos = nl + 1;
    }

    int64_t ageSec = std::max<int64_t>(0, nowSec - res.mtimeEpoch);
    bool decided = false;
    int64_t ctxWin = 0;
    int64_t ctxUsed = 0;

    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        std::string_view ln = *it;
        if (ln.size() < 12) continue;

        auto has = [&](const char* needle) {
            return ln.find(needle) != std::string_view::npos;
        };

        // Lightweight token / context extraction from tail (never reads full file)
        if (res.totalTokens == 0 || ctxWin <= 0 || ctxUsed <= 0) {
            if (has("\"usage\"") || has("token_usage") || has("total_tokens") ||
                has("model_context_window") || has("cache_read_input_tokens")) {
                std::string_view usageObj = extract_json_object_slice(ln, "usage");
                std::string_view totalObj = extract_json_object_slice(ln, "total_token_usage");
                std::string_view lastObj = extract_json_object_slice(ln, "last_token_usage");
                if (res.totalTokens == 0) {
                    int64_t t = sum_usage_tokens(totalObj);
                    if (t == 0) t = sum_usage_tokens(usageObj);
                    if (t == 0) t = sum_usage_tokens(lastObj);
                    if (t == 0) {
                        int64_t directTot = extract_json_int64_field(ln, "total_tokens");
                        if (directTot > 0) t = directTot;
                        else t = sum_usage_tokens(ln);
                    }
                    if (t > 0) res.totalTokens = t;
                }
                if (ctxWin <= 0) {
                    int64_t w = extract_json_int64_field(ln, "model_context_window");
                    if (w > 0) ctxWin = w;
                }
                if (ctxUsed <= 0) {
                    int64_t u = sum_usage_tokens(lastObj);
                    if (u <= 0) u = sum_usage_tokens(usageObj);
                    if (u > 0) ctxUsed = u;
                }
            }
        }

        if (res.cwd.empty() && has("\"cwd\":\"")) {
            std::string c = extract_json_str_unescaped(ln, "cwd");
            if (!c.empty()) res.cwd = normalize_path(utf8_to_wide(c));
        }
        if (res.model.empty() && has("\"model\":\"")) {
            std::string m = extract_json_str_unescaped(ln, "model");
            if (!m.empty() && m != "<synthetic>") res.model = utf8_to_wide(m);
        }
        if (res.customTitle.empty() && has("\"type\":\"custom-title\"")) {
            std::string ct = extract_json_str_unescaped(ln, "customTitle");
            if (!ct.empty()) res.customTitle = truncate_text(utf8_to_wide(ct), 46);
        }
        if (res.promptSummary.empty()) {
            if (has("\"type\":\"last-prompt\"")) {
                std::string p = extract_json_str_unescaped(ln, "lastPrompt");
                if (!p.empty()) res.promptSummary = truncate_text(utf8_to_wide(p), 42);
            } else if (has("\"type\":\"summary\"")) {
                std::string p = extract_json_str_unescaped(ln, "summary");
                if (!p.empty()) res.promptSummary = truncate_text(utf8_to_wide(p), 42);
            } else if (has("\"type\":\"user\"") && has("\"content\":\"")) {
                std::string p = extract_json_str_unescaped(ln, "content");
                if (!p.empty() && p.rfind("<", 0) != 0) {
                    res.promptSummary = truncate_text(utf8_to_wide(p), 42);
                }
            }
        }

        if (decided) continue;

        // Ignore bookkeeping lines that don't reflect live execution state
        if (has("\"type\":\"cost-state\"") || has("\"type\":\"last-prompt\"") ||
            has("\"type\":\"custom-title\"") || has("\"type\":\"progress\"") ||
            has("\"type\":\"queue-operation\"") ||
            has("\"type\":\"tools-used\"") || has("\"type\":\"file-history-snapshot\"") ||
            has("\"subtype\":\"away_summary\"")) {
            continue;
        }

        // 1. Explicit turn completion
        if (has("\"subtype\":\"turn_duration\"") ||
            (has("\"type\":\"assistant\"") &&
             (has("\"stop_reason\":\"end_turn\"") || has("\"stop_reason\":\"stop_sequence\"")))) {
            res.status = TaskStatus::Idle;
            res.actionHint = tr(zh, L"回合完成", L"Turn done");
            decided = true;
            continue;
        }

        // 2. Waiting on user question
        if (has("\"AskUserQuestion\"") && ageSec <= 1800) {
            res.status = TaskStatus::Waiting;
            res.actionHint = tr(zh, L"等待回答", L"Needs reply");
            decided = true;
            continue;
        }

        // 3. Active tool call / thinking / user turn in progress
        if (has("\"type\":\"assistant\"") && (has("\"type\":\"tool_use\"") || has("\"stop_reason\":\"tool_use\""))) {
            if (ageSec <= 600) {
                res.status = TaskStatus::Running;
                res.actionHint = tr(zh, L"调用工具", L"Running tool");
            } else {
                res.status = TaskStatus::Idle;
                res.actionHint = tr(zh, L"工具暂停", L"Tool paused");
            }
            decided = true;
            continue;
        }
        if (has("\"type\":\"assistant\"") && has("\"type\":\"thinking\"")) {
            if (ageSec <= 600) {
                res.status = TaskStatus::Running;
                res.actionHint = tr(zh, L"思考中", L"Thinking");
            } else {
                res.status = TaskStatus::Idle;
                res.actionHint = tr(zh, L"空闲", L"Idle");
            }
            decided = true;
            continue;
        }
        if (has("\"type\":\"assistant\"") &&
            (has("\"stop_reason\":null") || has("\"stop_reason\": null"))) {
            // Open mid-turn assistant output (streaming text before tool call / completion)
            if (ageSec <= 180) {
                res.status = TaskStatus::Running;
                res.actionHint = tr(zh, L"输出回复", L"Responding");
            } else {
                res.status = TaskStatus::Idle;
                res.actionHint = tr(zh, L"空闲", L"Idle");
            }
            decided = true;
            continue;
        }
        if (has("\"type\":\"user\"")) {
            if (ageSec <= 600) {
                res.status = TaskStatus::Running;
                res.actionHint = has("\"type\":\"tool_result\"") ? tr(zh, L"处理结果", L"Processing")
                                                                 : tr(zh, L"思考中", L"Thinking");
            } else {
                res.status = TaskStatus::Idle;
                res.actionHint = tr(zh, L"空闲", L"Idle");
            }
            decided = true;
            continue;
        }
    }

    if (ctxWin > 0 && ctxUsed > 0) {
        int64_t pct = (ctxUsed * 100) / ctxWin;
        res.contextUsedPct = static_cast<int>(std::clamp<int64_t>(pct, 0, 100));
    }

    if (!decided) {
        if (ageSec <= 25) {
            res.status = TaskStatus::Running;
            res.actionHint = tr(zh, L"执行中", L"Working");
        } else {
            res.status = TaskStatus::Idle;
            res.actionHint = tr(zh, L"空闲", L"Idle");
        }
    }
    return res;
}

} // namespace

void AgentTracker::poll_claude(const AppConfig& cfg, const ProcessScanner& ps,
                               int64_t nowSec, std::vector<AgentTask>& out) {
    const bool zh = resolve_is_chinese(cfg.langMode);
    // 1. Collect live Claude Code CLI processes
    std::vector<const LiveCliProcess*> liveClaude;
    std::vector<bool> usedLive;
    std::unordered_set<std::wstring> liveEncodedDirs;
    for (const auto& lp : ps.cli_processes()) {
        if (lp.kind == AgentKind::Claude) {
            liveClaude.push_back(&lp);
            usedLive.push_back(false);
            if (!lp.cwd.empty()) {
                std::wstring enc = encode_claude_project_dir(lp.cwd);
                for (wchar_t& c : enc) c = static_cast<wchar_t>(std::towlower(c));
                liveEncodedDirs.insert(enc);
            }
        }
    }

    auto matchLiveProcess = [&](const std::wstring& cwd, size_t& matchedIdx) -> const LiveCliProcess* {
        std::wstring cwdLow = lower_norm_path(cwd);
        for (size_t i = 0; i < liveClaude.size(); ++i) {
            if (!usedLive[i] && !cwdLow.empty() && lower_norm_path(liveClaude[i]->cwd) == cwdLow) {
                matchedIdx = i;
                return liveClaude[i];
            }
        }
        return nullptr;
    };

    // 2. Scan ~/.claude/projects/<encoded-dir>/*.jsonl (fast Win32 enumeration, skips old files)
    constexpr int64_t RECENT_WINDOW_SEC = 30 * 60;
    std::wstring projectsDir = claudeRoot_ + L"\\projects";

    struct CandidateSession {
        std::wstring jsonlPath;
        std::wstring dirPath;
        std::wstring sessionId;
        int64_t mtime = 0;
        bool dirMatchesLive = false;
    };
    std::vector<CandidateSession> candidates;

    WIN32_FIND_DATAW fdProj{};
    HANDLE hProj = FindFirstFileW((projectsDir + L"\\*").c_str(), &fdProj);
    if (hProj != INVALID_HANDLE_VALUE) {
        do {
            if (!(fdProj.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (wcscmp(fdProj.cFileName, L".") == 0 || wcscmp(fdProj.cFileName, L"..") == 0) continue;

            std::wstring dirName = fdProj.cFileName;
            std::wstring dirLow = dirName;
            for (wchar_t& c : dirLow) c = static_cast<wchar_t>(std::towlower(c));
            bool isLiveDir = (liveEncodedDirs.count(dirLow) > 0);

            std::wstring fullDir = projectsDir + L"\\" + dirName;
            CandidateSession newestInDir;
            WIN32_FIND_DATAW fdFile{};
            HANDLE hFile = FindFirstFileW((fullDir + L"\\*.jsonl").c_str(), &fdFile);
            if (hFile != INVALID_HANDLE_VALUE) {
                do {
                    if (fdFile.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                    int64_t mt = filetime_to_epoch_sec(fdFile.ftLastWriteTime);
                    bool isRecent = (nowSec - mt <= RECENT_WINDOW_SEC);
                    if (isRecent) {
                        std::wstring fn = fdFile.cFileName;
                        std::wstring sid = fn.size() > 6 ? fn.substr(0, fn.size() - 6) : fn;
                        candidates.push_back({fullDir + L"\\" + fn, fullDir, sid, mt, isLiveDir});
                    } else if (isLiveDir && mt > newestInDir.mtime) {
                        std::wstring fn = fdFile.cFileName;
                        std::wstring sid = fn.size() > 6 ? fn.substr(0, fn.size() - 6) : fn;
                        newestInDir = {fullDir + L"\\" + fn, fullDir, sid, mt, true};
                    }
                } while (FindNextFileW(hFile, &fdFile));
                FindClose(hFile);
            }
            if (isLiveDir && newestInDir.mtime > 0) {
                candidates.push_back(std::move(newestInDir));
            }
        } while (FindNextFileW(hProj, &fdProj));
        FindClose(hProj);
    }

    std::sort(candidates.begin(), candidates.end(), [](const CandidateSession& a, const CandidateSession& b) {
        return a.mtime > b.mtime;
    });

    for (const auto& cand : candidates) {
        ClaudeTailState tail = inspect_claude_jsonl_tail(cand.jsonlPath, nowSec, zh);
        if (!tail.valid) continue;

        size_t liveIdx = 0;
        const LiveCliProcess* matchedProc = matchLiveProcess(tail.cwd, liveIdx);
        bool isRecent = (nowSec - tail.mtimeEpoch <= RECENT_WINDOW_SEC);

        if (matchedProc == nullptr && !(cfg.showRecent && isRecent)) continue;
        if (matchedProc) usedLive[liveIdx] = true;

        // Inspect optional subagents directory: <projectDir>\<sessionId>\subagents\*.jsonl
        std::vector<SubagentInfo> subs;
        int activeSubs = 0;
        bool anySubWait = false;
        std::wstring subDir = cand.dirPath + L"\\" + cand.sessionId + L"\\subagents";
        WIN32_FIND_DATAW fdSub{};
        HANDLE hSub = FindFirstFileW((subDir + L"\\*.jsonl").c_str(), &fdSub);
        if (hSub != INVALID_HANDLE_VALUE) {
            do {
                if (fdSub.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                int64_t smt = filetime_to_epoch_sec(fdSub.ftLastWriteTime);
                if (nowSec - smt > 1800) continue;
                std::wstring fn = fdSub.cFileName;
                std::wstring label = fn.size() > 6 ? fn.substr(0, fn.size() - 6) : fn;
                if (label.rfind(L"agent-", 0) == 0) label = label.substr(6);
                size_t lastDash = label.rfind(L'-');
                if (lastDash != std::wstring::npos && label.size() - lastDash >= 8) {
                    label = label.substr(0, lastDash);
                }

                bool sRun = false, sWait = false;
                if (nowSec - smt <= 300) {
                    ClaudeTailState st = inspect_claude_jsonl_tail(subDir + L"\\" + fn, nowSec, zh);
                    sWait = (st.status == TaskStatus::Waiting);
                    sRun = (st.status == TaskStatus::Running);
                }
                if (sRun || sWait) ++activeSubs;
                if (sWait) anySubWait = true;
                subs.push_back({truncate_text(label, 20), sRun, sWait, smt});
            } while (FindNextFileW(hSub, &fdSub));
            FindClose(hSub);
        }

        TaskStatus st = tail.status;
        if (anySubWait) st = TaskStatus::Waiting;
        else if (activeSubs > 0 && st != TaskStatus::Waiting) st = TaskStatus::Running;
        if (st == TaskStatus::Idle && matchedProc == nullptr) st = TaskStatus::RecentDone;
        if (st == TaskStatus::RecentDone && !cfg.showRecent) continue;

        AgentTask t;
        t.kind = AgentKind::Claude;
        t.status = st;
        t.id = L"claude-" + cand.sessionId;
        t.workspacePath = !tail.cwd.empty() ? tail.cwd : (matchedProc ? matchedProc->cwd : L"");
        t.projectName = folder_basename(t.workspacePath);
        t.gitBranch = read_git_branch(t.workspacePath);
        t.summary = !tail.customTitle.empty() ? tail.customTitle
                  : (!tail.promptSummary.empty() ? tail.promptSummary : t.projectName);
        t.model = format_pretty_model(tail.model);
        t.sourceLabel = L"CLI";
        t.updatedEpochSec = tail.mtimeEpoch;
        for (const auto& s : subs) {
            if (s.updatedEpochSec > t.updatedEpochSec) t.updatedEpochSec = s.updatedEpochSec;
        }
        t.totalTokens = tail.totalTokens;
        t.contextUsedPct = tail.contextUsedPct;
        t.subagentCount = activeSubs;
        t.totalSubagents = static_cast<int>(subs.size());
        t.subagents = std::move(subs);

        t.detail = !tail.actionHint.empty() ? tail.actionHint : tr(zh, L"空闲", L"Idle");
        bool parentIdleWhileSubRuns = (activeSubs > 0) &&
            (t.detail == L"回合完成" || t.detail == L"空闲" ||
             t.detail == L"Turn done" || t.detail == L"Idle");
        if (parentIdleWhileSubRuns) {
            t.detail = (zh ? L"子代理运行 " : L"Subagents ") +
                       std::to_wstring(activeSubs) + L"/" + std::to_wstring(t.totalSubagents);
        } else if (activeSubs > 0) {
            t.detail += (zh ? L" · 子代理 " : L" · Sub ") + std::to_wstring(activeSubs) + L"/" + std::to_wstring(t.totalSubagents);
        } else if (t.totalSubagents > 0) {
            t.detail += zh ? (L" · " + std::to_wstring(t.totalSubagents) + L"子代理完成")
                           : (L" · " + std::to_wstring(t.totalSubagents) + L" subs done");
        }

        if (matchedProc) {
            t.hasLiveProcess = true;
            t.cliPid = matchedProc->pid;
            t.launchTime = matchedProc->launchTime;
            t.targetHwnd = matchedProc->terminalHwnd;
            t.windowHint = matchedProc->windowHint;
        } else {
            t.targetHwnd = ps.find_terminal_by_title(t.projectName, &t.windowHint);
        }
        out.push_back(std::move(t));
    }

    // 3. Any remaining live Claude Code CLI processes without a matched session file yet
    for (size_t i = 0; i < liveClaude.size(); ++i) {
        if (usedLive[i]) continue;
        const auto* lp = liveClaude[i];
        AgentTask t;
        t.kind = AgentKind::Claude;
        t.status = TaskStatus::Idle;
        t.id = L"claude-pid-" + std::to_wstring(lp->pid);
        t.workspacePath = lp->cwd;
        t.projectName = folder_basename(lp->cwd);
        t.gitBranch = read_git_branch(lp->cwd);
        t.summary = t.projectName;
        t.detail = tr(zh, L"等待输入", L"Ready");
        t.sourceLabel = L"CLI";
        t.updatedEpochSec = nowSec;
        t.hasLiveProcess = true;
        t.cliPid = lp->pid;
        t.launchTime = lp->launchTime;
        t.targetHwnd = lp->terminalHwnd;
        t.windowHint = lp->windowHint;
        out.push_back(std::move(t));
    }
}

} // namespace ap
