#pragma once

#include "process_win.hpp"
#include "types.hpp"
#include <unordered_map>
#include <vector>

namespace ap {

struct PollSnapshot {
    std::vector<AgentTask> tasks;
    int runningCount = 0;
    int waitingCount = 0;
    int idleCount = 0;
    int64_t polledAt = 0;
};

class AgentTracker {
public:
    AgentTracker();

    PollSnapshot poll(const AppConfig& cfg);

private:
    void poll_antigravity(const AppConfig& cfg, const ProcessScanner& ps,
                          int64_t nowSec, std::vector<AgentTask>& out);
    void poll_codex(const AppConfig& cfg, const ProcessScanner& ps,
                    int64_t nowSec, std::vector<AgentTask>& out);
    void poll_claude(const AppConfig& cfg, const ProcessScanner& ps,
                     int64_t nowSec, std::vector<AgentTask>& out);

    std::wstring homeDir_;
    std::wstring agyRoot_;
    std::wstring codexRoot_;
    std::wstring claudeRoot_;
    std::unordered_map<std::wstring, int64_t> runStartEpoch_;
    std::unordered_map<std::wstring, TaskStatus> prevStatus_;
    std::unordered_map<std::wstring, int64_t> lastRunDuration_;
    std::unordered_map<DWORD, std::wstring> cachedTabTitleByPid_;
    std::unordered_map<std::wstring, uint64_t> firstSeenSeq_;
    uint64_t nextFirstSeenSeq_ = 1;
};

} // namespace ap
