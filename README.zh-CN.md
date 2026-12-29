<div align="center">

<img src="docs/images/app-icon.png" alt="AgentPulse 图标" width="84" />

# AgentPulse

**轻量、原生、Apple 玻璃风格的 Windows 全局悬浮监控窗（HUD）**  
实时追踪多个并发运行的 **Codex CLI**、**Antigravity CLI** 与 **Claude Code CLI** 任务进度，支持**一键还原并精准切回最小化的终端标签页**。

[English](README.md) | **简体中文**

[![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-0A84FF?style=flat-square&logo=windows)](https://github.com/wangyitu1999/agent-pulse/releases)
[![Language](https://img.shields.io/badge/C%2B%2B20-Win32%20%2B%20Direct2D-30D158?style=flat-square)](https://github.com/wangyitu1999/agent-pulse)
[![Binary Size](https://img.shields.io/badge/Single%20EXE-~684%20KB-7D8BFF?style=flat-square)](https://github.com/wangyitu1999/agent-pulse/releases/latest)
[![Memory](https://img.shields.io/badge/Private%20RAM-~13--16%20MB-3CD3FE?style=flat-square)](#性能与内存占用)
[![License](https://img.shields.io/badge/License-MIT-F5F5F7?style=flat-square)](LICENSE)

<br/>

<img src="docs/images/zh/tier-standard.png" alt="AgentPulse 标准模式" width="540" />

</div>

---

## ✨ 为什么做 AgentPulse？

当你同时在后台开着 4～5 个终端标签页跑 **Codex**、**Antigravity** 和 **Claude Code**，把终端最小化去干别的事时：
- 不想反复 `Alt + Tab` 切回窗口检查“跑完了没？是不是卡在审批了？”
- 不想为了一个小状态窗装一个吃掉 200 MB 内存的 Electron 应用；
- 希望看到某个任务完成或待确认时，**点一下就能直接把最小化的 Windows Terminal 恢复并切到对应的那个标签页**。

**AgentPulse** 使用纯 **C++20 + Win32 原生分层透明窗口 + Direct2D / DirectWrite + Windows 内置 `winsqlite3.dll`** 编写——**零第三方运行时依赖，单文件仅 ~684 KB**。

---

## 🎯 核心特性

- **三合一原生直读（免代理 / 零隐私上传）**
  - **OpenAI Codex CLI**（`~/.codex`）：读取 `state_5.sqlite`（模型、推理强度如 `GPT-6.3 Astra High`、重命名标题）与 rollout JSONL 尾部事件，自动聚合子 Agent 进度，支持从 VS Code 恢复到 CLI 的会话无缝合并。
  - **Google Antigravity CLI**（`~/.gemini/antigravity-cli`）：读取 `conversation_summaries.db`、活动会话 `.db` 最新步骤与 `gen_metadata` 原生模型/推理强度（如 `Gemini Neon High`）。
  - **Anthropic Claude Code CLI**（`~/.claude`）：同时兼容原生 `claude.exe` 与 npm 版 `node.exe`，读取 `projects/*/*.jsonl` 与 `subagents/*.jsonl`。
- **一键直达最小化的终端标签页**
  - 通过进程父子链与 PEB 工作目录自动关联宿主窗口（`Windows Terminal`、`CMD`、`PowerShell`、`VS Code`）；
  - 点击任务卡片，不仅能还原最小化窗口，还通过 Windows 原生 **UI Automation** 精准切换到 **Windows Terminal 内对应的那个并排标签页**。
- **4 档宽度自适应渐进 UI（拖边缘自由缩放）**
  - 鼠标放在窗口边缘/四角即可流畅拖拽缩放，界面信息密度随宽度自动切换，拒绝拥挤与乱截断。
- **自动跟随 Windows 桌面语言（中 / 英双语）**
  - 启动自动检测 Windows 系统显示语言（`GetUserDefaultUILanguage()`），中文桌面自动显示中文，英文/海外系统自动显示英文，右键菜单也支持一键手动切换。
- **实时动态发现 + 1.5 秒自动清理**
  - 无需重启程序：新开终端 1.5 秒内自动出现，叉掉终端 1.5 秒内自动消失。
- **Apple Liquid Glass 质感与实用细节**
  - Direct2D/DirectWrite 矢量渲染官方品牌 Logo（Codex / Antigravity / Claude）；
  - 顶栏自带 **图钉置顶按钮**、**鼠标穿透模式**（启动永不锁死）、**程序自身 CPU/RAM 实时监控**；
  - 完成 / 待确认 / 停滞托盘气泡提醒 + 可选轻提示音、单卡片静音、工具/状态筛选子菜单、Wide 模式 Token/上下文进度条、多显示器边界保护、手动检查更新（零后台联网）、开机自启与配置持久化。

---

## 📐 4 档自适应缩放预览

拖动窗口左右边缘（`220px` ～ `920px`）自动在不同信息密度间平滑切换：

| 档位 | 宽度范围 | 展示策略 |
| --- | --- | --- |
| **Mini 迷你条** | `220 – 339 px` | 单行极简灵动条：状态点 + 官方 Logo + 任务名 + 状态，适合贴屏边缘常驻 |
| **Compact 紧凑** | `340 – 459 px` | 独立 Logo 方标 + 完整任务名 / 第二行展示模型与实时进度 |
| **Standard 标准** | `460 – 619 px` | 顶栏展开自身 `CPU/MB` 监控 + 完整品牌胶囊 `[Logo] Codex / Antigravity / Claude` |
| **Wide 宽屏详情** | `620 – 920 px` | 补充终端宿主标识，并在第三行**直接平铺子 Agent 实时状态胶囊** |

<table>
  <tr>
    <td align="center" width="38%">
      <img src="docs/images/zh/tier-mini.png" alt="Mini 迷你条" /><br/>
      <sub><b>Mini 迷你条 (280px)</b></sub>
    </td>
    <td align="center" width="62%">
      <img src="docs/images/zh/tier-compact.png" alt="Compact 紧凑双行" /><br/>
      <sub><b>Compact 紧凑双行 (400px)</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" colspan="2">
      <img src="docs/images/zh/tier-wide.png" alt="Wide 宽屏详情" width="700" /><br/>
      <sub><b>Wide 宽屏详情模式 (700px) — 自动展开子 Agent 状态胶囊</b></sub>
    </td>
  </tr>
</table>

---

## ⚡ 性能与内存占用

| 方案 | 运行时依赖 | 安装包 / EXE 体积 | 实测常驻私有内存 |
| --- | --- | --- | --- |
| Electron 桌面浮窗 | Chromium + Node.js | ~120–250 MB | ~150–300 MB |
| Tauri v2 浮窗 | WebView2 | ~5–15 MB | ~35–60 MB |
| **AgentPulse (本项目)** | **无（纯 Win32 原生）** | **~684 KB（单文件）** | **~13–16 MB** |

---

## 📦 下载与安装（Releases）

前往 [**Releases 页面**](https://github.com/wangyitu1999/agent-pulse/releases/latest) 选择以下任意一种方式（均原生兼容 **Windows 10 1903+ 与 Windows 11 x64**）：

- **方式一：标准安装包（推荐）** — 下载 `AgentPulse-Setup-vX.Y.Z-windows-x64.exe`
  - 无需管理员权限，默认安装到当前用户目录；
  - 自动生成带自定义图标的**桌面快捷方式**与**开始菜单入口**，支持勾选开机自启与标准控制面板卸载。
- **方式二：绿色便携版** — 下载 `AgentPulse-vX.Y.Z-windows-x64.zip`
  - 解压后双击 `AgentPulse.exe` 即可运行（配置文件 `AgentPulse.ini` 保存在同目录）；
  - 随时可在悬浮窗或托盘右键点击 **创建桌面快捷方式** / **开机自动启动**。

---

## ⌨️ 交互与快捷键

| 操作 / 快捷键 | 功能 |
| --- | --- |
| **左键点击任务卡片** | 还原最小化的终端窗口并精准切换到对应标签页 |
| **上下拖拽任务卡片** | 自由调整卡片排序（自动记忆；默认按终端打开顺序，永不乱跳） |
| **拖拽顶栏** | 移动悬浮窗位置（自动记忆） |
| **拖拽边缘 / 四角** | 左右调宽（触发 4 档自适应 UI）；上下等比缩放字号与尺寸 |
| **点击顶栏图钉图标** / `Ctrl + Alt + P` | 置顶钉住 / 取消置顶 |
| **点击穿透图标** / `Ctrl + Alt + T` | 开关鼠标穿透模式（穿透时双击托盘图标或再按快捷键解除） |
| `Ctrl + Alt + 1..9` | 直接跳转到对应序号任务卡片的终端标签页 |
| `Ctrl + Alt + H` | 显示 / 隐藏悬浮窗 |
| **右键悬浮窗 / 托盘图标** | 快速切换会话、单卡片静音、筛选、透明度、字号、语言（自动 / 中文 / English）、通知/提示音、检查更新、开机自启、重置位置 |

---

## 🛠️ 从源码编译

需要 Visual Studio 2022（或 Build Tools，勾选「使用 C++ 的桌面开发」与 Windows 10/11 SDK）：

```bat
build.bat
```

产物位于 `bin\AgentPulse.exe`。本地打包 Release：

```powershell
# 运行解析器回归测试
.\scripts\run-tests.bat

# 本地打包 Release
powershell -ExecutionPolicy Bypass -File .\scripts\package-release.ps1 -Version 1.2.0
```

---

## 🔒 隐私说明

- **100% 本地只读**：仅以只读方式读取本机 `~/.codex`、`~/.gemini/antigravity-cli`、`~/.claude` 下的本地状态元数据与进程信息；
- **零后台网络请求**：无任何埋点、遥测、代理或对话上传；仅在你手动点击「检查更新」时通过 Windows 内置 `WinHTTP` 查询 GitHub Releases。

---

## 📄 开源协议与致谢

- 本项目基于 [MIT License](LICENSE) 开源。
- 品牌矢量路径参考自 [LobeHub Icons](https://github.com/lobehub/lobe-icons)，相关商标归 OpenAI、Google、Anthropic 各自所有。
- Antigravity 本地元数据字段映射参考了 [LH-03/agent-monitor-hud](https://github.com/LH-03/agent-monitor-hud) 与 [AGY Lens](https://github.com/xukp20/agy-lens)。
