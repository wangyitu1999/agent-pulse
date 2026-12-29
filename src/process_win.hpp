#pragma once

#include "types.hpp"
#include <unordered_map>
#include <vector>
#include <windows.h>

namespace ap {

struct LiveCliProcess {
    DWORD pid = 0;
    DWORD parentPid = 0;
    uint64_t launchTime = 0; // Creation FILETIME of tab shell (or CLI process) for stable opening order
    AgentKind kind = AgentKind::Antigravity;
    std::wstring exeName;
    std::wstring cwd;
    std::wstring cmdLine;
    HWND terminalHwnd = nullptr;
    std::wstring windowHint;
};

struct WindowInfo {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    std::wstring title;
    std::wstring className;
    std::wstring procName;
    bool minimized = false;
};

class ProcessScanner {
public:
    // Refresh snapshot of running processes, top-level windows, and interactive CLI instances
    void scan();

    const std::vector<LiveCliProcess>& cli_processes() const { return cliProcs_; }

    // Find a VS Code window matching a workspace folder name (fallback: any VS Code window)
    HWND find_vscode_window(const std::wstring& folderName) const;

    // Find a terminal window whose title mentions folderName (fallback when PID not directly matched)
    HWND find_terminal_by_title(const std::wstring& folderName, std::wstring* hintOut = nullptr) const;

    // Reliably restore a minimized window and bring it to foreground
    static bool restore_and_focus(HWND hwnd);

    // Restore window AND switch to the exact matching tab inside Windows Terminal (via UI Automation)
    static bool restore_and_focus_task(HWND hwnd, AgentKind kind,
                                       const std::wstring& projectName,
                                       const std::wstring& summary);

    // Dry-run helper for --probe-tabs: find best matching tab index & name in a Windows Terminal window
    static bool find_matching_terminal_tab(HWND hwnd, AgentKind kind,
                                           const std::wstring& projectName,
                                           const std::wstring& summary,
                                           int& tabIndexOut, std::wstring& tabNameOut);

private:
    struct ProcEntry {
        DWORD pid = 0;
        DWORD parentPid = 0;
        std::wstring nameLower;
        std::wstring nameOrig;
    };

    static bool read_peb_strings(DWORD pid, std::wstring& cwdOut, std::wstring& cmdOut);
    static uint64_t get_process_create_time(DWORD pid);
    uint64_t find_shell_launch_time(DWORD startPid) const;
    HWND find_ancestor_window(DWORD startPid, const std::wstring& folderHint, std::wstring& hintOut) const;

    std::unordered_map<DWORD, ProcEntry> procMap_;
    std::unordered_map<DWORD, std::vector<DWORD>> childrenMap_;
    std::vector<WindowInfo> windows_;
    std::unordered_map<DWORD, std::vector<size_t>> pidToWinIdx_;
    std::vector<LiveCliProcess> cliProcs_;
};

} // namespace ap
