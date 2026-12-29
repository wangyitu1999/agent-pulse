#include "hud_window.hpp"
#include "tracker.hpp"

#include <cstdio>
#include <cstring>
#include <windows.h>

static int run_probe_mode() {
    ap::AppConfig cfg;
    ap::AgentTracker tracker;
    ap::PollSnapshot snap = tracker.poll(cfg);

    std::string out;
    char buf[1024]{};
    std::snprintf(buf, sizeof(buf),
                  "AgentPulse Probe | Total=%zu Running=%d Waiting=%d Idle=%d\r\n",
                  snap.tasks.size(), snap.runningCount, snap.waitingCount, snap.idleCount);
    out += buf;

    for (const auto& t : snap.tasks) {
        const char* kind = (t.kind == ap::AgentKind::Antigravity) ? "AGY"
                         : (t.kind == ap::AgentKind::Claude)      ? "CLD" : "CDX";
        const char* st = (t.status == ap::TaskStatus::Waiting) ? "WAITING"
                       : (t.status == ap::TaskStatus::Running) ? "RUNNING"
                       : (t.status == ap::TaskStatus::Idle)    ? "IDLE" : "DONE";
        int tabIdx = -1;
        std::wstring tabName;
        if (t.targetHwnd) {
            ap::ProcessScanner::find_matching_terminal_tab(
                t.targetHwnd, t.kind, t.projectName, t.summary, tabIdx, tabName);
        }
        std::snprintf(buf, sizeof(buf),
                      "  [%s][%s] title=%s | proj=%s | git=%s | model=%s | detail=%s | tab=[%d]\r\n",
                      kind, st,
                      ap::wide_to_utf8(t.summary).c_str(),
                      ap::wide_to_utf8(t.projectName).c_str(),
                      ap::wide_to_utf8(t.gitBranch).c_str(),
                      ap::wide_to_utf8(t.model).c_str(),
                      ap::wide_to_utf8(t.detail).c_str(),
                      tabIdx);
        out += buf;
    }

    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!hOut || hOut == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        }
    }
    if (hOut && hOut != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hOut, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
    }
    return 0;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int) {
    // Enable Per-Monitor V2 DPI awareness for crisp text on high-DPI displays
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    if (lpCmdLine && wcsstr(lpCmdLine, L"--probe") != nullptr) {
        return run_probe_mode();
    }
    if (lpCmdLine && wcsstr(lpCmdLine, L"--preview") != nullptr) {
        bool demo = (wcsstr(lpCmdLine, L"--demo") != nullptr);
        int langOverride = -1;
        if (wcsstr(lpCmdLine, L"--lang=en") != nullptr) langOverride = 2;
        else if (wcsstr(lpCmdLine, L"--lang=zh") != nullptr) langOverride = 1;
        int wOverride = 0;
        const wchar_t* wp = wcsstr(lpCmdLine, L"--width=");
        if (wp) wOverride = _wtoi(wp + 8);
        std::wstring outPath;
        const wchar_t* op = wcsstr(lpCmdLine, L"--out=");
        if (op) {
            const wchar_t* start = op + 6;
            const wchar_t* end = start;
            if (*start == L'"') {
                ++start;
                end = wcschr(start, L'"');
                outPath = end ? std::wstring(start, end) : std::wstring(start);
            } else {
                while (*end && *end != L' ') ++end;
                outPath.assign(start, end);
            }
        } else {
            std::wstring suffix = (wOverride > 0) ? (L"\\preview_" + std::to_wstring(wOverride) + L".png") : L"\\preview.png";
            outPath = ap::get_exe_dir() + suffix;
        }
        return ap::HudWindow::render_preview_png(outPath, wOverride, demo, langOverride) ? 0 : 1;
    }

    // Single-instance guard
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\AgentPulse_SingleInstance_Mutex");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(L"AgentPulseHudWindow", nullptr);
        if (existing) {
            ShowWindow(existing, SW_SHOWNOACTIVATE);
            SetWindowPos(existing, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        CloseHandle(hMutex);
        return 0;
    }

    int exitCode = 0;
    {
        ap::HudWindow hud;
        if (hud.create(hInstance)) {
            exitCode = hud.run_message_loop();
        } else {
            exitCode = 1;
        }
    }

    if (hMutex) CloseHandle(hMutex);
    return exitCode;
}
