<div align="center">

<img src="docs/images/app-icon.png" alt="AgentPulse Icon" width="84" />

# AgentPulse

**Ultra-lightweight native Windows transparent HUD for tracking multiple AI coding CLIs**  
Monitor **Codex CLI**, **Antigravity CLI**, and **Claude Code CLI** in real time—with **one-click restore straight to the exact minimized terminal tab**.

**English** | [简体中文](README.zh-CN.md)

[![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-0A84FF?style=flat-square&logo=windows)](https://github.com/wangyitu1999/agent-pulse/releases)
[![Language](https://img.shields.io/badge/C%2B%2B20-Win32%20%2B%20Direct2D-30D158?style=flat-square)](https://github.com/wangyitu1999/agent-pulse)
[![Binary Size](https://img.shields.io/badge/Single%20EXE-~684%20KB-7D8BFF?style=flat-square)](https://github.com/wangyitu1999/agent-pulse/releases/latest)
[![Memory](https://img.shields.io/badge/Private%20RAM-~13--16%20MB-3CD3FE?style=flat-square)](#performance--footprint)
[![License](https://img.shields.io/badge/License-MIT-F5F5F7?style=flat-square)](LICENSE)

<br/>

<img src="docs/images/tier-standard.png" alt="AgentPulse Standard HUD" width="540" />

</div>

---

## ✨ Why AgentPulse?

When you run 4–5 concurrent **Codex**, **Antigravity**, and **Claude Code** sessions in minimized terminal tabs while working on something else:
- You shouldn't have to keep pressing `Alt + Tab` to check if an agent finished or got stuck waiting for approval.
- You shouldn't spend 200 MB of RAM on an Electron app just for a corner status widget.
- Clicking a finished or waiting task should **restore your minimized Windows Terminal and jump directly to that exact tab**.

**AgentPulse** is built with pure **C++20 + Win32 Layered Windows + Direct2D / DirectWrite + built-in `winsqlite3.dll`**—**zero external runtimes, single ~684 KB `.exe`**.

---

## 🎯 Key Features

- **Native Read-Only Support for 3 Coding Agent CLIs**
  - **OpenAI Codex CLI** (`~/.codex`): Reads `state_5.sqlite` (model + reasoning effort like `GPT-6.3 Astra High`, renamed thread titles) and rollout JSONL tails, folds subagent progress, and merges resumed VS Code threads cleanly.
  - **Google Antigravity CLI** (`~/.gemini/antigravity-cli`): Reads `conversation_summaries.db`, live step progress, and `gen_metadata` protobuf model + reasoning effort (e.g. `Gemini Neon High`).
  - **Anthropic Claude Code CLI** (`~/.claude`): Detects both native `claude.exe` and npm `node.exe` processes, reads `projects/*/*.jsonl` and `subagents/*.jsonl`.
- **One-Click Restore to Exact Minimized Terminal Tab**
  - Walks the process tree + PEB working directory to link each agent to its host (`Windows Terminal`, `CMD`, `PowerShell`, or `VS Code`).
  - Uses Windows **UI Automation** on click (zero idle memory overhead) to restore minimized Windows Terminal and switch straight to the matching tab.
- **4-Tier Adaptive Responsive UI (Drag Edges to Resize)**
  - Drag any edge or corner (`220px` – `920px`) and the HUD adapts its information density automatically instead of awkwardly clipping text.
- **Auto-Detect Windows Desktop Language**
  - Automatically switches between **English** and **Simplified Chinese** based on `GetUserDefaultUILanguage()`, with a 1-click override in the context menu (`Language → System Auto / English / 简体中文`).
- **Apple Liquid Glass Craft & Zero-Clutter Controls**
  - Crisp Direct2D vector brand marks (Codex, Antigravity, Claude) + top-bar **Pushpin Always-on-Top**, **Click-Through** (never locked across restarts), **live self CPU/RAM monitor**, gentle completion/approval/stall tray alerts with per-card mute, tool & status filters, Wide-mode token/context bar, multi-monitor bounds clamping, optional **on-demand Update Check**, and 1.5s live discovery & auto-cleanup when tabs open or close.

---

## 📐 4-Tier Adaptive Responsive Layout

Drag the left/right edges (`220px` – `920px`) to smoothly transition across 4 information-density tiers:

| Tier | Width | Layout Behavior |
| --- | --- | --- |
| **Mini** | `220 – 339 px` | Ultra-slim 1-line strip: status dot + official logo + title + state |
| **Compact** | `340 – 459 px` | Standalone logo squircle + full title / model + live progress on line 2 |
| **Standard** | `460 – 619 px` | Header self CPU/RAM pill + full brand capsules (`[Logo] Codex / Antigravity / Claude`) |
| **Wide** | `620 – 920 px` | Adds host terminal tag + **inline live Subagent status pills** on row 3 |

<table>
  <tr>
    <td align="center" width="38%">
      <img src="docs/images/tier-mini.png" alt="Mini Mode" /><br/>
      <sub><b>Mini Strip (280px)</b></sub>
    </td>
    <td align="center" width="62%">
      <img src="docs/images/tier-compact.png" alt="Compact Mode" /><br/>
      <sub><b>Compact Card (400px)</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" colspan="2">
      <img src="docs/images/tier-wide.png" alt="Wide Pro Mode" width="700" /><br/>
      <sub><b>Wide Pro Mode (700px) — Inline Subagent Pills</b></sub>
    </td>
  </tr>
</table>

---

## ⚡ Performance & Footprint

| Approach | Runtime Dependencies | Package / Binary | Typical Private RAM |
| --- | --- | --- | --- |
| Electron Overlay | Chromium + Node.js | ~120–250 MB | ~150–300 MB |
| Tauri v2 Overlay | WebView2 | ~5–15 MB | ~35–60 MB |
| **AgentPulse** | **None (Pure Win32)** | **~684 KB (Single EXE)** | **~13–16 MB** |

---

## 📦 Download & Install

Go to [**GitHub Releases**](https://github.com/wangyitu1999/agent-pulse/releases/latest) and choose either package:

- **Option 1 — Windows Installer (Recommended)**: `AgentPulse-Setup-vX.Y.Z-windows-x64.exe`
  - Standard Windows installer (no UAC admin required, installs to `%LOCALAPPDATA%\Programs\AgentPulse`).
  - Automatically creates **Desktop** & **Start Menu** shortcuts with the custom app icon, optional **Launch at Startup**, and clean Add/Remove Programs uninstaller.
- **Option 2 — Portable ZIP**: `AgentPulse-vX.Y.Z-windows-x64.zip`
  - Extract and run `AgentPulse.exe` directly (`AgentPulse.ini` is saved beside the executable).
  - Right-click the HUD or tray icon → **Create Desktop Shortcut** or **Launch at Startup** anytime.

**Supported OS:** **Windows 10 (1903+)** and **Windows 11 (x64)**. No `.NET`, `VC++ Redistributable`, or `WebView2` required.

---

## ⌨️ Controls & Shortcuts

| Action / Hotkey | Behavior |
| --- | --- |
| **Click a task card** | Restore minimized terminal and switch to the exact tab |
| **Drag a task card up / down** | Manually reorder cards (order auto-saved; default follows terminal open order) |
| **Drag header bar** | Move HUD anywhere (position auto-saved) |
| **Drag edges / corners** | Left/Right adapts width & UI tier; Top/Bottom scales font size |
| **Pushpin button** / `Ctrl + Alt + P` | Toggle Pin Always on Top |
| **Click-Through button** / `Ctrl + Alt + T` | Toggle mouse click-through (double-click tray icon to unlock anytime) |
| `Ctrl + Alt + 1..9` | Jump directly to the corresponding task card's terminal tab |
| `Ctrl + Alt + H` | Show / Hide HUD |
| **Right-click HUD / Tray** | Quick-switch sessions, mute card, filters, opacity, font size, language (`Auto / English / 中文`), alerts, check for updates, autostart, reset |

---

## 🛠️ Build from Source

Requires Visual Studio 2022 (or Build Tools) with **Desktop development with C++** and Windows 10/11 SDK.

```bat
build.bat
```

Output binary: `bin\AgentPulse.exe`.

```powershell
# Run parser regression tests
.\scripts\run-tests.bat

# Probe live detected CLI sessions and matched Windows Terminal tabs
.\bin\AgentPulse.exe --probe

# Package release ZIP + SHA256SUMS.txt locally
powershell -ExecutionPolicy Bypass -File .\scripts\package-release.ps1 -Version 1.2.0
```

---

## 🔒 Privacy

- **100% Local & Read-Only**: Only reads local session metadata under `~/.codex`, `~/.gemini/antigravity-cli`, and `~/.claude`.
- **Zero Background Network Calls**: No telemetry, no analytics, no proxy, and no prompt/credential transmission. Update checks only run when you explicitly click **Check for Updates** (via Windows built-in `WinHTTP`).

---

## 📄 License & Credits

- Released under the [MIT License](LICENSE).
- Brand vector paths adapted from [LobeHub Icons](https://github.com/lobehub/lobe-icons); all trademarks belong to OpenAI, Google, and Anthropic respectively.
- Antigravity local metadata schema informed by [LH-03/agent-monitor-hud](https://github.com/LH-03/agent-monitor-hud) and [AGY Lens](https://github.com/xukp20/agy-lens).
