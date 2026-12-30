#include "process_win.hpp"

#include <algorithm>
#include <cwctype>
#include <oleauto.h>
#include <tlhelp32.h>
#include <uiautomation.h>
#include <winternl.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

namespace ap {

static std::wstring to_lower_w(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& c : out) c = static_cast<wchar_t>(std::towlower(c));
    return out;
}

static bool contains_icase(const std::wstring& hay, const std::wstring& needle) {
    if (needle.empty()) return false;
    return to_lower_w(hay).find(to_lower_w(needle)) != std::wstring::npos;
}

using fn_NtQueryInformationProcess = NTSTATUS(NTAPI*)(
    HANDLE, PROCESSINFOCLASS, PVOID, ULONG, PULONG);

bool ProcessScanner::read_peb_strings(DWORD pid, std::wstring& cwdOut, std::wstring& cmdOut) {
    static fn_NtQueryInformationProcess pNtQIP = reinterpret_cast<fn_NtQueryInformationProcess>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
    if (!pNtQIP) return false;

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hProc) return false;

    bool ok = false;
    PROCESS_BASIC_INFORMATION pbi{};
    ULONG retLen = 0;
    if (pNtQIP(hProc, ProcessBasicInformation, &pbi, sizeof(pbi), &retLen) == 0 && pbi.PebBaseAddress) {
        uintptr_t pebAddr = reinterpret_cast<uintptr_t>(pbi.PebBaseAddress);
        uintptr_t procParams = 0;
        SIZE_T bytesRead = 0;
        // x64 PEB -> ProcessParameters at offset 0x20
        if (ReadProcessMemory(hProc, reinterpret_cast<LPCVOID>(pebAddr + 0x20),
                              &procParams, sizeof(procParams), &bytesRead) && procParams != 0) {
            struct RemoteUnicodeStr {
                USHORT Length;
                USHORT MaximumLength;
                ULONG Pad;
                uintptr_t Buffer;
            };
            auto readUS = [&](size_t offset, std::wstring& target) {
                RemoteUnicodeStr us{};
                SIZE_T br = 0;
                if (!ReadProcessMemory(hProc, reinterpret_cast<LPCVOID>(procParams + offset),
                                       &us, sizeof(us), &br)) return false;
                if (us.Length == 0 || us.Length > 32768 || us.Buffer == 0) return false;
                size_t wcharCount = us.Length / sizeof(wchar_t);
                target.resize(wcharCount);
                if (!ReadProcessMemory(hProc, reinterpret_cast<LPCVOID>(us.Buffer),
                                       target.data(), wcharCount * sizeof(wchar_t), &br)) {
                    target.clear();
                    return false;
                }
                while (!target.empty() && target.back() == L'\0') target.pop_back();
                return true;
            };
            // x64 RTL_USER_PROCESS_PARAMETERS: CurrentDirectory.DosPath at 0x38, CommandLine at 0x70
            bool gotCwd = readUS(0x38, cwdOut);
            bool gotCmd = readUS(0x70, cmdOut);
            if (gotCwd) cwdOut = normalize_path(cwdOut);
            ok = gotCwd || gotCmd;
        }
    }
    CloseHandle(hProc);
    return ok;
}

uint64_t ProcessScanner::get_process_create_time(DWORD pid) {
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return 0;
    FILETIME ftCreate{}, ftExit{}, ftKernel{}, ftUser{};
    uint64_t res = 0;
    if (GetProcessTimes(hProc, &ftCreate, &ftExit, &ftKernel, &ftUser)) {
        res = (static_cast<uint64_t>(ftCreate.dwHighDateTime) << 32) | ftCreate.dwLowDateTime;
    }
    CloseHandle(hProc);
    return res;
}

uint64_t ProcessScanner::find_shell_launch_time(DWORD startPid) const {
    // Walk up the process tree to find the root tab shell (e.g. pwsh.exe / cmd.exe right under
    // WindowsTerminal.exe or explorer.exe) so ordering matches the exact terminal/tab opening order!
    DWORD anchorPid = startPid;
    DWORD cur = startPid;
    for (int depth = 0; depth < 12; ++depth) {
        auto pit = procMap_.find(cur);
        if (pit == procMap_.end()) break;

        const std::wstring& nm = pit->second.nameLower;
        bool isShell = (nm == L"cmd.exe" || nm == L"pwsh.exe" || nm == L"powershell.exe" ||
                        nm == L"bash.exe" || nm == L"mintty.exe" || nm == L"wsl.exe" ||
                        nm == L"openconsole.exe");
        if (isShell) anchorPid = cur;

        DWORD parent = pit->second.parentPid;
        if (parent == 0 || parent == cur) break;
        auto ppit = procMap_.find(parent);
        if (ppit == procMap_.end()) break;

        const std::wstring& pnm = ppit->second.nameLower;
        if (pnm == L"windowsterminal.exe" || pnm == L"code.exe" || pnm == L"code - insiders.exe" ||
            pnm == L"explorer.exe" || pnm == L"wezterm-gui.exe" || pnm == L"alacritty.exe" ||
            pnm == L"services.exe") {
            // `cur` is the direct tab/window child launched inside the terminal host
            anchorPid = cur;
            break;
        }
        cur = parent;
    }

    uint64_t t = get_process_create_time(anchorPid);
    if (t == 0 && anchorPid != startPid) t = get_process_create_time(startPid);
    return t;
}

void ProcessScanner::scan() {
    procMap_.clear();
    childrenMap_.clear();
    windows_.clear();
    pidToWinIdx_.clear();
    cliProcs_.clear();

    // 1. Snapshot all processes
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                ProcEntry e;
                e.pid = pe.th32ProcessID;
                e.parentPid = pe.th32ParentProcessID;
                e.nameOrig = pe.szExeFile;
                e.nameLower = to_lower_w(e.nameOrig);
                procMap_[e.pid] = e;
                childrenMap_[e.parentPid].push_back(e.pid);
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }

    // 2. Enumerate top-level visible windows (note: minimized windows STILL have IsWindowVisible == TRUE)
    struct EnumCtx {
        ProcessScanner* self;
    } ctx{this};

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<EnumCtx*>(lp);
        if (!IsWindowVisible(hwnd)) return TRUE;
        if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (exStyle & WS_EX_TOOLWINDOW) return TRUE;

        wchar_t cls[128]{};
        GetClassNameW(hwnd, cls, 128);
        if (wcscmp(cls, L"AgentPulseHudWindow") == 0) return TRUE;
        if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 ||
            wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"ApplicationFrameWindow") == 0) {
            // Note: WindowsTerminal uses CASCADIA_HOSTING_WINDOW_CLASS, not ApplicationFrameWindow
            if (wcscmp(cls, L"ApplicationFrameWindow") != 0) return TRUE;
        }

        wchar_t title[512]{};
        GetWindowTextW(hwnd, title, 512);
        if (title[0] == L'\0' && wcscmp(cls, L"ConsoleWindowClass") != 0 &&
            wcscmp(cls, L"CASCADIA_HOSTING_WINDOW_CLASS") != 0) {
            return TRUE;
        }

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0) return TRUE;

        WindowInfo wi;
        wi.hwnd = hwnd;
        wi.pid = pid;
        wi.title = title;
        wi.className = cls;
        wi.minimized = (IsIconic(hwnd) != FALSE);
        auto it = c->self->procMap_.find(pid);
        if (it != c->self->procMap_.end()) {
            wi.procName = it->second.nameLower;
        }
        size_t idx = c->self->windows_.size();
        c->self->windows_.push_back(std::move(wi));
        c->self->pidToWinIdx_[pid].push_back(idx);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    // 3. Identify interactive agy.exe, codex.exe, and Claude Code (claude.exe / node.exe claude-code) instances
    for (const auto& [pid, p] : procMap_) {
        bool isAgy = (p.nameLower == L"agy.exe" || p.nameLower == L"antigravity-cli.exe");
        bool isCodex = (p.nameLower == L"codex.exe");
        bool isClaudeBin = (p.nameLower == L"claude.exe");
        bool isNode = (p.nameLower == L"node.exe");
        if (!isAgy && !isCodex && !isClaudeBin && !isNode) continue;

        std::wstring cwd, cmd;
        read_peb_strings(pid, cwd, cmd);
        std::wstring cmdLow = to_lower_w(cmd);

        bool isClaude = isClaudeBin;
        if (isNode) {
            bool mentionsClaude = (cmdLow.find(L"claude-code") != std::wstring::npos ||
                                   cmdLow.find(L"@anthropic-ai\\claude") != std::wstring::npos ||
                                   cmdLow.find(L"@anthropic-ai/claude") != std::wstring::npos);
            if (!mentionsClaude) continue;
            if (cmdLow.find(L"--mcp") != std::wstring::npos ||
                cmdLow.find(L"mcp-server") != std::wstring::npos ||
                cmdLow.find(L"chrome-native-host") != std::wstring::npos) {
                continue;
            }
            isClaude = true;
        }

        // Skip background daemons / servers
        if (isCodex) {
            if (cmdLow.find(L"app-server") != std::wstring::npos ||
                cmdLow.find(L"--managed-daemon") != std::wstring::npos ||
                cmdLow.find(L"mcp-server") != std::wstring::npos) {
                continue;
            }
        }
        if (isAgy) {
            if (cmdLow.find(L"daemon") != std::wstring::npos ||
                cmdLow.find(L"language_server") != std::wstring::npos ||
                cmdLow.find(L"--bg-updater") != std::wstring::npos ||
                cmdLow.find(L"--updater") != std::wstring::npos ||
                cmdLow.find(L"--mcp") != std::wstring::npos ||
                cmdLow.find(L"mcp-server") != std::wstring::npos) {
                continue;
            }
            // Skip child helper processes spawned by another agy.exe / antigravity-cli.exe
            auto parIt = procMap_.find(p.parentPid);
            if (parIt != procMap_.end() &&
                (parIt->second.nameLower == L"agy.exe" || parIt->second.nameLower == L"antigravity-cli.exe")) {
                continue;
            }
        }
        if (isClaudeBin) {
            if (cmdLow.find(L"--mcp") != std::wstring::npos ||
                cmdLow.find(L"mcp-server") != std::wstring::npos) {
                continue;
            }
        }

        LiveCliProcess lp;
        lp.pid = pid;
        lp.parentPid = p.parentPid;
        lp.launchTime = find_shell_launch_time(pid);
        lp.kind = isAgy ? AgentKind::Antigravity
                : (isCodex ? AgentKind::Codex : AgentKind::Claude);
        lp.exeName = p.nameOrig;
        lp.cwd = cwd;
        lp.cmdLine = cmd;

        std::wstring folder = folder_basename(cwd);
        lp.terminalHwnd = find_ancestor_window(pid, folder, lp.windowHint);
        cliProcs_.push_back(std::move(lp));
    }

    // Keep cliProcs_ deterministically ordered by terminal/shell opening time (oldest first)
    std::sort(cliProcs_.begin(), cliProcs_.end(), [](const LiveCliProcess& a, const LiveCliProcess& b) {
        if (a.launchTime != b.launchTime) {
            if (a.launchTime == 0) return false;
            if (b.launchTime == 0) return true;
            return a.launchTime < b.launchTime;
        }
        return a.pid < b.pid;
    });
}

HWND ProcessScanner::find_ancestor_window(DWORD startPid, const std::wstring& folderHint, std::wstring& hintOut) const {
    auto pickBestWindow = [&](const std::vector<size_t>& indices) -> HWND {
        if (indices.empty()) return nullptr;
        for (size_t idx : indices) {
            if (contains_icase(windows_[idx].title, folderHint)) {
                return windows_[idx].hwnd;
            }
        }
        return windows_[indices[0]].hwnd;
    };

    auto labelForProc = [](const std::wstring& pname) -> std::wstring {
        if (pname == L"windowsterminal.exe") return L"Terminal";
        if (pname == L"cmd.exe" || pname == L"conhost.exe") return L"CMD";
        if (pname == L"pwsh.exe" || pname == L"powershell.exe") return L"PowerShell";
        if (pname == L"code.exe" || pname == L"code - insiders.exe") return L"VSCode";
        if (pname == L"mintty.exe") return L"GitBash";
        if (pname == L"wezterm-gui.exe") return L"WezTerm";
        if (pname == L"alacritty.exe") return L"Alacritty";
        return pname;
    };

    DWORD cur = startPid;
    for (int depth = 0; depth < 12; ++depth) {
        auto pit = procMap_.find(cur);
        if (pit == procMap_.end()) break;

        // Direct window owned by this process
        auto wit = pidToWinIdx_.find(cur);
        if (wit != pidToWinIdx_.end() && !wit->second.empty()) {
            HWND h = pickBestWindow(wit->second);
            if (h) {
                hintOut = labelForProc(pit->second.nameLower);
                return h;
            }
        }

        // Classic console: cmd.exe / pwsh.exe / powershell.exe spawns a child conhost.exe that owns ConsoleWindowClass
        auto cit = childrenMap_.find(cur);
        if (cit != childrenMap_.end()) {
            for (DWORD childPid : cit->second) {
                auto cpit = procMap_.find(childPid);
                if (cpit != procMap_.end() && cpit->second.nameLower == L"conhost.exe") {
                    auto cwit = pidToWinIdx_.find(childPid);
                    if (cwit != pidToWinIdx_.end() && !cwit->second.empty()) {
                        HWND h = pickBestWindow(cwit->second);
                        if (h) {
                            hintOut = labelForProc(pit->second.nameLower);
                            return h;
                        }
                    }
                }
            }
        }

        DWORD next = pit->second.parentPid;
        if (next == 0 || next == cur) break;
        cur = next;
    }

    return nullptr;
}

HWND ProcessScanner::find_vscode_window(const std::wstring& folderName) const {
    HWND fallback = nullptr;
    HWND substrMatch = nullptr;
    std::wstring lowFolder = to_lower_w(folderName);
    for (const auto& w : windows_) {
        bool isVsCode = (w.procName == L"code.exe" || w.procName == L"code - insiders.exe");
        if (!isVsCode) continue;
        if (!fallback) fallback = w.hwnd;
        if (lowFolder.empty()) continue;

        std::wstring lowTitle = to_lower_w(w.title);
        // Prefer delimiter-bounded workspace folder match in VS Code titles:
        // "file - folder - Visual Studio Code", "folder - Visual Studio Code", "folder (Workspace) - ..."
        if (lowTitle.find(L" - " + lowFolder + L" - ") != std::wstring::npos ||
            lowTitle.rfind(lowFolder + L" - ", 0) == 0 ||
            lowTitle.find(L" - " + lowFolder + L" (") != std::wstring::npos ||
            lowTitle.rfind(lowFolder + L" (", 0) == 0 ||
            lowTitle == lowFolder) {
            return w.hwnd;
        }
        if (!substrMatch && lowTitle.find(lowFolder) != std::wstring::npos) {
            substrMatch = w.hwnd;
        }
    }
    return substrMatch ? substrMatch : fallback;
}

HWND ProcessScanner::find_terminal_by_title(const std::wstring& folderName, std::wstring* hintOut) const {
    for (const auto& w : windows_) {
        bool isTerm = (w.procName == L"windowsterminal.exe" || w.procName == L"cmd.exe" ||
                       w.procName == L"conhost.exe" || w.procName == L"pwsh.exe" ||
                       w.procName == L"powershell.exe" || w.procName == L"wezterm-gui.exe" ||
                       w.procName == L"alacritty.exe" || w.className == L"ConsoleWindowClass" ||
                       w.className == L"CASCADIA_HOSTING_WINDOW_CLASS");
        if (!isTerm) continue;
        if (!folderName.empty() && contains_icase(w.title, folderName)) {
            if (hintOut) *hintOut = (w.procName == L"windowsterminal.exe") ? L"Terminal" : L"CMD";
            return w.hwnd;
        }
    }
    return nullptr;
}

bool ProcessScanner::restore_and_focus(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;

    if (IsIconic(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
    } else if (!IsWindowVisible(hwnd)) {
        ShowWindow(hwnd, SW_SHOW);
    }

    HWND fg = GetForegroundWindow();
    DWORD curTid = GetCurrentThreadId();
    DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    DWORD targetTid = GetWindowThreadProcessId(hwnd, nullptr);

    bool attachedFg = false;
    bool attachedTarget = false;
    if (fgTid && fgTid != curTid) {
        attachedFg = (AttachThreadInput(curTid, fgTid, TRUE) != FALSE);
    }
    if (targetTid && targetTid != curTid && targetTid != fgTid) {
        attachedTarget = (AttachThreadInput(curTid, targetTid, TRUE) != FALSE);
    }

    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);

    if (attachedTarget) AttachThreadInput(curTid, targetTid, FALSE);
    if (attachedFg) AttachThreadInput(curTid, fgTid, FALSE);

    // Fallback if Windows still refuses foreground switch
    if (GetForegroundWindow() != hwnd) {
        // Briefly toggle TOPMOST -> NOTOPMOST to surface window visibly
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetForegroundWindow(hwnd);
    }
    return true;
}

namespace {

int score_terminal_tab(const std::wstring& tabName, AgentKind kind,
                       const std::wstring& projectName, const std::wstring& summary) {
    if (tabName.empty()) return -1;
    std::wstring lowTab = to_lower_w(tabName);
    std::wstring lowProj = to_lower_w(projectName);
    std::wstring lowSum = to_lower_w(summary);

    int score = 0;

    // 1. Agent tab title format signature:
    //    Antigravity CLI formats tabs as: "● <title> · <folder>" or "⚙ - · <folder>"
    //    Codex CLI formats tabs as: "<title> | <folder>"
    //    Claude Code formats tabs as: "✳ <title>" or "<braille-spinner> <title>" or mentions "claude"
    bool hasMiddleDotSep = (tabName.find(L" \x00B7 ") != std::wstring::npos); // " · "
    bool hasPipeSep = (tabName.find(L" | ") != std::wstring::npos);
    bool hasClaudeMark = (lowTab.find(L"claude") != std::wstring::npos) ||
                         (!tabName.empty() && (tabName.front() == L'\x2733' ||
                          (tabName.front() >= 0x2800 && tabName.front() <= 0x28FF)));
    if (kind == AgentKind::Antigravity) {
        if (hasMiddleDotSep) score += 40;
        else if (hasPipeSep || hasClaudeMark) score -= 25;
    } else if (kind == AgentKind::Codex) {
        if (hasPipeSep) score += 40;
        else if (hasMiddleDotSep || hasClaudeMark) score -= 25;
    } else { // AgentKind::Claude
        if (hasClaudeMark) score += 45;
        else if (hasMiddleDotSep || hasPipeSep) score -= 25;
    }

    // Split tab title into left (title) and right (folder) parts if separator present
    std::wstring leftPart, rightPart;
    size_t sepPos = hasMiddleDotSep ? tabName.rfind(L" \x00B7 ")
                  : (hasPipeSep ? tabName.rfind(L" | ") : std::wstring::npos);
    if (sepPos != std::wstring::npos) {
        leftPart = to_lower_w(tabName.substr(0, sepPos));
        rightPart = to_lower_w(tabName.substr(sepPos + 3));
        // Trim leading status symbols ("● ", "⚙ ", "• ", "✦ ", spaces) and Codex "[ ! ] Action Required | " prefix
        auto trimLeft = [](std::wstring& s) {
            while (!s.empty() &&
                   (s.front() == L' ' || s.front() == L'\t' || s.front() == L'\x25CF' ||
                    s.front() == L'\x2699' || s.front() == L'\x2022' || s.front() == L'\x2726')) {
                s.erase(s.begin());
            }
        };
        trimLeft(leftPart);
        const std::wstring actReqPrefix = L"[ ! ] action required | ";
        if (leftPart.rfind(actReqPrefix, 0) == 0) {
            leftPart.erase(0, actReqPrefix.size());
            trimLeft(leftPart);
        }
        while (!leftPart.empty() && (leftPart.back() == L' ' || leftPart.back() == L'\t')) {
            leftPart.pop_back();
        }
        while (!rightPart.empty() && (rightPart.front() == L' ' || rightPart.front() == L'\t')) {
            rightPart.erase(rightPart.begin());
        }
        while (!rightPart.empty() && (rightPart.back() == L' ' || rightPart.back() == L'\t' ||
                                      rightPart.back() == L'\\' || rightPart.back() == L'/')) {
            rightPart.pop_back();
        }
    }

    // 2. Project folder matching
    if (!lowProj.empty()) {
        if (!rightPart.empty() && rightPart == lowProj) {
            score += 70;
        } else {
            size_t pos = lowTab.find(lowProj);
            if (pos != std::wstring::npos) {
                auto isSep = [](wchar_t c) {
                    return c == L' ' || c == L'|' || c == L'\x00B7' || c == L'\\' ||
                           c == L'/' || c == L':' || c == L'-' || c == L'(' || c == L')';
                };
                bool leftOk = (pos == 0 || isSep(lowTab[pos - 1]));
                size_t endPos = pos + lowProj.size();
                bool rightOk = (endPos >= lowTab.size() || isSep(lowTab[endPos]));
                score += (leftOk && rightOk) ? 45 : 30;
            } else {
                // Bare placeholder title (e.g. "● -" / "⚙ -" while CLI updates its OSC title): avoid strong penalty
                std::wstring strippedTab = lowTab;
                while (!strippedTab.empty() &&
                       (strippedTab.front() == L' ' || strippedTab.front() == L'\t' ||
                        strippedTab.front() == L'\x25CF' || strippedTab.front() == L'\x2699' ||
                        strippedTab.front() == L'\x2022' || strippedTab.front() == L'\x2726')) {
                    strippedTab.erase(strippedTab.begin());
                }
                while (!strippedTab.empty() && (strippedTab.back() == L' ' || strippedTab.back() == L'\t')) {
                    strippedTab.pop_back();
                }
                bool isBarePlaceholder = (leftPart == L"-" && rightPart.empty()) ||
                                         (strippedTab == L"-");
                if (isBarePlaceholder) {
                    score += (kind == AgentKind::Antigravity) ? 10 : 0;
                } else {
                    // Different project folder -> strongly penalize
                    score -= 60;
                }
            }
        }
    }

    // 3. Conversation title / summary matching (crucial when multiple tabs share the same project!)
    bool genericSummary = lowSum.empty() ||
                          lowSum.find(L"交互终端就绪") != std::wstring::npos ||
                          lowSum.find(L"interactive cli") != std::wstring::npos ||
                          lowSum.find(L"会话") != std::wstring::npos;
    if (!genericSummary && !leftPart.empty() && leftPart != L"-") {
        // Strip trailing ellipsis from summary if present
        std::wstring cleanSum = lowSum;
        while (!cleanSum.empty() && (cleanSum.back() == L'\x2026' || cleanSum.back() == L'.' || cleanSum.back() == L' ')) {
            cleanSum.pop_back();
        }
        if (cleanSum == leftPart) {
            score += 150;
        } else if (cleanSum.size() >= 3 && (leftPart.find(cleanSum) != std::wstring::npos ||
                                            cleanSum.find(leftPart) != std::wstring::npos)) {
            score += 120;
        } else if (cleanSum.size() >= 6 && leftPart.size() >= 6 &&
                   cleanSum.substr(0, 6) == leftPart.substr(0, 6)) {
            score += 90;
        }
    } else if (kind == AgentKind::Antigravity && leftPart == L"-") {
        // Untitled Antigravity conversation (tab shows "⚙ - · <folder>")
        if (!lowSum.empty() && lowSum.size() > 16) {
            score += 25;
        }
    }

    return score;
}

bool select_or_find_wt_tab(HWND hwnd, AgentKind kind,
                           const std::wstring& projectName, const std::wstring& summary,
                           bool doSelect, int* tabIndexOut, std::wstring* tabNameOut) {
    if (!hwnd || !IsWindow(hwnd)) return false;

    wchar_t cls[128]{};
    GetClassNameW(hwnd, cls, 128);
    if (wcscmp(cls, L"CASCADIA_HOSTING_WINDOW_CLASS") != 0) {
        return false; // Not a Windows Terminal window (e.g. standalone CMD / VSCode)
    }

    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool shouldUninit = SUCCEEDED(hrInit);

    bool matched = false;
    IUIAutomation* uia = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&uia))) && uia) {
        IUIAutomationElement* root = nullptr;
        if (SUCCEEDED(uia->ElementFromHandle(hwnd, &root)) && root) {
            VARIANT varTab;
            VariantInit(&varTab);
            varTab.vt = VT_I4;
            varTab.lVal = UIA_TabItemControlTypeId;

            IUIAutomationCondition* cond = nullptr;
            if (SUCCEEDED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, varTab, &cond)) && cond) {
                IUIAutomationElementArray* tabs = nullptr;
                if (SUCCEEDED(root->FindAll(TreeScope_Descendants, cond, &tabs)) && tabs) {
                    int count = 0;
                    tabs->get_Length(&count);

                    int bestIdx = -1;
                    int bestScore = 0;
                    std::wstring bestName;
                    IUIAutomationElement* bestElem = nullptr;

                    for (int i = 0; i < count; ++i) {
                        IUIAutomationElement* elem = nullptr;
                        if (FAILED(tabs->GetElement(i, &elem)) || !elem) continue;
                        BSTR bname = nullptr;
                        std::wstring name;
                        if (SUCCEEDED(elem->get_CurrentName(&bname)) && bname) {
                            name.assign(bname, SysStringLen(bname));
                            SysFreeString(bname);
                        }

                        int sc = score_terminal_tab(name, kind, projectName, summary);
                        if (sc > bestScore) {
                            bestScore = sc;
                            bestIdx = i;
                            bestName = name;
                            if (bestElem) bestElem->Release();
                            bestElem = elem;
                        } else {
                            elem->Release();
                        }
                    }

                    if (bestElem && bestScore > 0) {
                        matched = true;
                        if (tabIndexOut) *tabIndexOut = bestIdx;
                        if (tabNameOut) *tabNameOut = bestName;

                        if (doSelect) {
                            IUIAutomationSelectionItemPattern* selPat = nullptr;
                            if (SUCCEEDED(bestElem->GetCurrentPatternAs(UIA_SelectionItemPatternId,
                                                                        IID_PPV_ARGS(&selPat))) && selPat) {
                                selPat->Select();
                                selPat->Release();
                            } else {
                                IUIAutomationInvokePattern* invPat = nullptr;
                                if (SUCCEEDED(bestElem->GetCurrentPatternAs(UIA_InvokePatternId,
                                                                            IID_PPV_ARGS(&invPat))) && invPat) {
                                    invPat->Invoke();
                                    invPat->Release();
                                }
                            }
                        }
                        bestElem->Release();
                    }
                    tabs->Release();
                }
                cond->Release();
            }
            VariantClear(&varTab);
            root->Release();
        }
        uia->Release();
    }

    if (shouldUninit) CoUninitialize();
    return matched;
}

} // namespace

bool ProcessScanner::find_matching_terminal_tab(HWND hwnd, AgentKind kind,
                                                const std::wstring& projectName,
                                                const std::wstring& summary,
                                                int& tabIndexOut, std::wstring& tabNameOut) {
    tabIndexOut = -1;
    tabNameOut.clear();
    return select_or_find_wt_tab(hwnd, kind, projectName, summary, false, &tabIndexOut, &tabNameOut);
}

bool ProcessScanner::restore_and_focus_task(HWND hwnd, AgentKind kind,
                                            const std::wstring& projectName,
                                            const std::wstring& summary) {
    if (!hwnd || !IsWindow(hwnd)) return false;

    bool wasMinimized = (IsIconic(hwnd) != FALSE);
    bool ok = restore_and_focus(hwnd);
    if (wasMinimized) {
        Sleep(45); // Give Windows Terminal XAML tab strip a brief moment to realize after restore
    }

    // Try switching to the exact matching tab inside Windows Terminal
    if (!select_or_find_wt_tab(hwnd, kind, projectName, summary, true, nullptr, nullptr)) {
        // Fallback: if multiple Windows Terminal windows exist, search all of them
        struct WtCtx {
            HWND skip;
            AgentKind kind;
            const std::wstring* proj;
            const std::wstring* sum;
            HWND foundHwnd;
        } ctx{hwnd, kind, &projectName, &summary, nullptr};

        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<WtCtx*>(lp);
            if (h == c->skip || !IsWindowVisible(h)) return TRUE;
            wchar_t cls[128]{};
            GetClassNameW(h, cls, 128);
            if (wcscmp(cls, L"CASCADIA_HOSTING_WINDOW_CLASS") != 0) return TRUE;
            int idx = -1;
            std::wstring name;
            if (select_or_find_wt_tab(h, c->kind, *c->proj, *c->sum, false, &idx, &name)) {
                c->foundHwnd = h;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ctx));

        if (ctx.foundHwnd) {
            bool min2 = (IsIconic(ctx.foundHwnd) != FALSE);
            restore_and_focus(ctx.foundHwnd);
            if (min2) Sleep(45);
            select_or_find_wt_tab(ctx.foundHwnd, kind, projectName, summary, true, nullptr, nullptr);
        }
    }
    return ok;
}

} // namespace ap
