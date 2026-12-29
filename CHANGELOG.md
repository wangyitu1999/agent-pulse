# Changelog

All notable changes to **AgentPulse** are documented in this file.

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
