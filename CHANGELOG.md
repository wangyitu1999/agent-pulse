# Changelog

All notable changes to **AgentPulse** are documented in this file.

## [1.2.2] - 2026-12-31

### Added
- **Unread-Done Badge (`待查看` / `Unread`)**: Finished tasks stay highlighted with a subtle green border and label until you click the card (or `Ctrl+Alt+1..9` / tray quick-switch), start a new turn, or focus its standalone terminal/VS Code window.
- **Row-Aligned Persistent Side Alert Bubbles**: Replaced system tray balloons for task transitions with Apple Liquid Glass side bubbles aligned to the matching task card row (auto-flips to the right edge when needed). Bubbles stay visible with manual `×` dismiss until the card is clicked, its window is focused, or the task state changes.

### Changed
- **Refreshed App Icon**: Replaced `AgentPulse.ico` (7 resolutions, `16px`–`256px`) and `docs/images/app-icon.png` with a new light ceramic squircle design featuring interwoven status ribbons around `>_`.

### Fixed
- **Open-Turn State Tracking (Codex / Claude Code / Antigravity)**: Keeps Codex `Running` after mid-turn `"phase":"commentary"` messages; handles Claude Code `"stop_reason":null`, `stop_sequence`, and skips `progress`/`queue-operation` lines; widens open-turn timeouts to `600s`; raises Antigravity subagent query limit from `40` to `120`.
- **Windows Terminal Placeholder Matching**: Strips leading status symbols (`●`/`⚙`/`•`/`✦`) when matching bare `-` placeholder tab titles so clicks still switch tabs cleanly.
- **Duplicate `agy.exe` Helper Card**: Filters `--bg-updater` / `--updater` / `--mcp` / `mcp-server` and child `agy.exe` helper subprocesses to prevent phantom duplicate cards.

## [1.2.1] - 2026-12-29

### Fixed
- **False Stall Alerts During Subagent / Swarm Waves**: Antigravity now tracks child subagent `.db`, `.db-wal`, and `.lock` mtimes alongside summary timestamps, folds subagent activity into the parent task's `updatedEpochSec` across Antigravity / Codex / Claude, and widens the stall grace window to `max(stallThresholdSec * 3, 900)` while subagents are actively running or waiting.

## [1.2.0] - 2026-12-29

### Added
- **Quick-Switch Hotkeys & Tray List**: Global `Ctrl+Alt+1..9` hotkeys jump straight to the corresponding terminal tab; right-clicking the tray icon now lists up to 9 active sessions for one-click switching.
- **Native Tray Balloon Alerts & Per-Card Mute**: Configurable tray notifications (`NativeNotify`) distinguish Waiting, Done (with run duration), and rising-edge stalled (`StallThresholdSec`) alerts without repeating. Right-click any card to mute/unmute alerts per session (`MutedTasks`).
- **Tool & Status Filters**: Right-click submenu to toggle `Codex`, `Antigravity`, `Claude`, and `Active Only` while preserving terminal launch order and custom card order.
- **Duration, Multi-Session & Token Polish**: Shows live Running elapsed time and brief completed burst duration (`lastRunDurationSec`); disambiguates duplicate workspace cards with git branch / `#PID`; renders compact token counts and context usage progress bars in Wide mode when reported locally (tail-only read, zero full-file scan).
- **Multi-Monitor & DPI Bounds Protection**: Handles `WM_DISPLAYCHANGE` and `WM_DPICHANGED` to clamp offscreen HUD positions back into a visible monitor work area.
- **On-Demand Update Check**: Manual **Check for Updates** menu item using Windows built-in `WinHTTP` (5s timeout, zero startup or background network calls).
- **Parser Regression Tests**: Zero-dependency C++20 test suite (`tests/test_parsers.cpp`, `scripts/run-tests.bat`) covering path normalization, URI decoding, model formatting, ISO timestamps, and i18n helpers.

### Improved
- Hardened host matching for `code - insiders.exe`, `wezterm-gui.exe`, and `alacritty.exe`, plus refined Windows Terminal tab scoring (UI Automation remains strictly click/probe-only).

## [1.1.1] - 2026-12-29

### Fixed
- **Instant `/rename` Sync**: Codex CLI (`~/.codex/session_index.jsonl`) and Claude Code (`custom-title` events) now reflect `/rename` changes within 1.5 seconds without waiting for SQLite checkpoints.

## [1.1.0] - 2026-12-29

### Added
- Custom Apple-style Liquid Glass multi-resolution application icon (`16px`–`256px` `.ico`) and Win32 `VS_VERSION_INFO` embedded directly into `AgentPulse.exe`.
- Standard Windows 10 / 11 x64 Inno Setup installer (`AgentPulse-Setup-v1.1.0-windows-x64.exe`, user-level install, Desktop & Start Menu shortcuts, optional Launch at Startup, clean uninstall) built automatically by GitHub Actions alongside the portable ZIP.
- Built-in **Create Desktop Shortcut** action in the HUD and system tray context menu (bilingual EN/ZH) with native tray confirmation notification.
- **Stable Terminal Launch Order & Drag-and-Drop Reordering**: Task cards now stay anchored in their exact terminal/CMD opening order (via host shell creation time) instead of jumping when status changes, with smooth vertical drag-to-reorder persistence and a 1-click **Reset Card Order** menu option.

## [1.0.0] - 2026-12-29

### Added
- Native C++20 Win32 + Direct2D / DirectWrite transparent always-on-top HUD (~460 KB single EXE, ~13–16 MB private RAM).
- Local read-only live progress tracking for **OpenAI Codex CLI**, **Google Antigravity CLI**, and **Anthropic Claude Code CLI**.
- Official crisp vector brand badges (`[Logo] Codex`, `[Logo] Antigravity`, `[Logo] Claude`).
- Model + reasoning effort display (e.g. `GPT-6.3 Astra High`, `Gemini Neon High`, `Claude Sonnet 4.6`).
- Subagent progress tracking (collapsed badge on cards, multi-line hover breakdown, and inline subagent pills in Wide mode).
- Click-to-restore minimized `Windows Terminal` / `CMD` / `PowerShell` / `VS Code` windows, including UI Automation tab-level switching inside Windows Terminal.
- 4-tier responsive adaptive UI (`Mini` / `Compact` / `Standard` / `Wide`) via smooth mouse edge & corner resizing.
- Top-bar pushpin always-on-top toggle (`Ctrl+Alt+P`), click-through toggle (`Ctrl+Alt+T`, never locked on restart), visibility toggle (`Ctrl+Alt+H`), and real-time self CPU/RAM telemetry pill.
- Gentle completion & waiting-for-approval glow alerts with optional native chime and system tray menu (opacity, font scale, autostart, reset).
- Auto-detect Windows desktop UI language (`English` / `简体中文`) with 1-click menu override.
- Automated GitHub Actions release workflow and local release packager script.
