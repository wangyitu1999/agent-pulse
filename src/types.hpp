#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace ap {

enum class AgentKind {
    Antigravity,
    Codex,
    Claude
};

enum class TaskStatus {
    Waiting = 0,   // Needs user input / approval
    Running = 1,   // Actively thinking / calling tools
    Idle = 2,      // Terminal alive, task idle/done
    RecentDone = 3 // Recently completed session (no live CLI matched)
};

struct SubagentInfo {
    std::wstring name;
    bool running = false;
    bool waiting = false;
    int64_t updatedEpochSec = 0;
};

struct AgentTask {
    AgentKind kind = AgentKind::Antigravity;
    TaskStatus status = TaskStatus::Idle;
    std::wstring id;
    std::wstring projectName;   // Folder basename, e.g. "my-project"
    std::wstring workspacePath; // Normalized full path
    std::wstring summary;       // Short title / rename (shown prominently on Line 1)
    std::wstring detail;        // Current action, e.g. "Running tool" / "Sub 1/6"
    std::wstring model;         // Pretty-cased model + reasoning effort, e.g. "GPT-6.3 Astra High"
    std::wstring gitBranch;     // Current git branch of workspace, e.g. "main"
    std::wstring sourceLabel;   // "CLI" or "VSC"
    int64_t updatedEpochSec = 0;
    int64_t runStartEpochSec = 0; // When current Running burst began
    bool maybeStalled = false;    // Running with no activity for > 3 min
    int subagentCount = 0;        // Currently active subagents
    int totalSubagents = 0;       // Recent + active subagents
    std::vector<SubagentInfo> subagents;
    int stepCount = 0;
    int64_t totalTokens = 0;        // Cumulative tokens if reported locally (0 = unavailable)
    int contextUsedPct = -1;        // 0..100 context window usage if available (-1 = unavailable)
    int64_t lastRunDurationSec = 0; // Duration of most recent completed Running burst
    uint64_t launchTime = 0;    // Host shell / process creation FILETIME (stable opening order)
    DWORD cliPid = 0;           // Live agy.exe or codex.exe PID if matched
    HWND targetHwnd = nullptr;  // Restorable terminal / VSCode HWND
    std::wstring windowHint;    // e.g. "Terminal" / "CMD" / "VSCode"
    bool hasLiveProcess = false;
};

struct AppConfig {
    int posX = -1;
    int posY = -1;
    int customWidth = 520;      // Logical width (220..920): Mini / Compact / Standard / Wide adaptive UI!
    int opacity = 224;          // 0..255 (~88% Apple Dark Glass)
    bool alwaysOnTop = true;    // Pinned to front of all windows
    bool clickThrough = false;
    bool collapsed = false;
    bool showRecent = false;    // Default OFF: only show live open windows (closed tabs vanish in 1.5s!)
    bool includeVscode = true;  // Include active VS Code Codex sessions
    bool soundAlert = true;     // Gentle native chime on Done / Waiting transition
    bool nativeNotify = true;   // Tray balloon notification on Waiting / Done / Stalled
    bool showCodex = true;      // Filter: show Codex CLI tasks
    bool showAntigravity = true;// Filter: show Antigravity CLI tasks
    bool showClaude = true;     // Filter: show Claude Code CLI tasks
    bool activeOnly = false;    // Filter: show only Waiting / Running tasks
    int stallThresholdSec = 180;// Seconds before Running task with no activity is marked stalled
    int fontScalePct = 100;     // 75..150, adjustable via menu or vertical/corner resize
    int langMode = 0;           // 0 = Auto (Windows UI language), 1 = zh-CN, 2 = en-US
};

// String & path helpers
std::wstring utf8_to_wide(const std::string& s);
std::string wide_to_utf8(const std::wstring& s);
std::wstring normalize_path(const std::wstring& raw);
std::wstring folder_basename(const std::wstring& path);
std::wstring decode_file_uri(const std::string& uri);
std::wstring truncate_text(const std::wstring& s, size_t maxChars);
std::wstring format_relative_time(int64_t epochSec, int64_t nowSec);
int64_t now_epoch_sec();
int64_t filetime_to_epoch_sec(const FILETIME& ft);
int64_t get_file_mtime_epoch(const std::wstring& path);
int64_t parse_iso8601_utc_epoch(const std::string& iso);
std::wstring get_user_home_dir();
std::wstring get_exe_dir();
std::wstring read_git_branch(const std::wstring& workspacePath);
std::wstring format_pretty_model(const std::wstring& rawModel, const std::wstring& effort = L"");

} // namespace ap
