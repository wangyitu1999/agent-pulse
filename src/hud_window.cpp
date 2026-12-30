#include "hud_window.hpp"
#include "brand_icons.hpp"
#include "i18n.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <unordered_set>
#include <wincodec.h>
#include <windowsx.h>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")

namespace ap {

namespace {

constexpr UINT WM_APP_TRAY = WM_APP + 10;
constexpr UINT WM_APP_SNAPSHOT = WM_APP + 11;
constexpr UINT WM_APP_UPDATE_RESULT = WM_APP + 12;

constexpr wchar_t APP_VERSION[] = L"1.2.1";

constexpr UINT_PTR TIMER_ANIM = 1;
constexpr UINT_PTR TIMER_TOOLTIP = 2;

constexpr int HOTKEY_TOGGLE_VIS = 101;
constexpr int HOTKEY_TOGGLE_CT = 102;
constexpr int HOTKEY_TOGGLE_PIN = 103;
constexpr int HOTKEY_TASK_BASE = 201; // 201..209 -> Ctrl+Alt+1..9

constexpr UINT IDM_TOGGLE_VIS = 1001;
constexpr UINT IDM_TOGGLE_PIN = 1002;
constexpr UINT IDM_TOGGLE_CT = 1003;
constexpr UINT IDM_TOGGLE_COLLAPSE = 1004;
constexpr UINT IDM_OPACITY_95 = 1010;
constexpr UINT IDM_OPACITY_88 = 1011;
constexpr UINT IDM_OPACITY_78 = 1012;
constexpr UINT IDM_OPACITY_65 = 1013;
constexpr UINT IDM_OPACITY_50 = 1014;
constexpr UINT IDM_FONT_SMALL = 1016;
constexpr UINT IDM_FONT_MED = 1017;
constexpr UINT IDM_FONT_LARGE = 1018;
constexpr UINT IDM_LANG_AUTO = 1026;
constexpr UINT IDM_LANG_ZH = 1027;
constexpr UINT IDM_LANG_EN = 1028;
constexpr UINT IDM_TOGGLE_RECENT = 1020;
constexpr UINT IDM_TOGGLE_VSCODE = 1021;
constexpr UINT IDM_TOGGLE_AUTOSTART = 1022;
constexpr UINT IDM_CREATE_SHORTCUT = 1029;
constexpr UINT IDM_TOGGLE_SOUND = 1025;
constexpr UINT IDM_TOGGLE_NOTIFY = 1032;
constexpr UINT IDM_FILTER_CODEX = 1033;
constexpr UINT IDM_FILTER_AGY = 1034;
constexpr UINT IDM_FILTER_CLAUDE = 1035;
constexpr UINT IDM_FILTER_ACTIVE_ONLY = 1036;
constexpr UINT IDM_TOGGLE_MUTE_CARD = 1037;
constexpr UINT IDM_CHECK_UPDATE = 1031;
constexpr UINT IDM_RESET_POS = 1023;
constexpr UINT IDM_RESET_ORDER = 1030;
constexpr UINT IDM_REFRESH = 1024;
constexpr UINT IDM_QUICK_SWITCH_BASE = 1200; // 1200..1208
constexpr UINT IDM_EXIT = 1099;

constexpr int MAX_VISIBLE_TASKS = 8;

constexpr int EDGE_LEFT = 1;
constexpr int EDGE_RIGHT = 2;
constexpr int EDGE_TOP = 4;
constexpr int EDGE_BOTTOM = 8;

template <typename T>
void safe_release(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

bool pt_in_rect(const RECT& r, int x, int y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

D2D1_COLOR_F rgba(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f) {
    return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

D2D1_COLOR_F hex_col(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(
        ((rgb >> 16) & 0xFF) / 255.0f,
        ((rgb >> 8) & 0xFF) / 255.0f,
        (rgb & 0xFF) / 255.0f,
        a);
}

// Apple HIG Dark Mode Semantic System Colors (verified from apple-design-skill tokens.md)
constexpr uint32_t APPLE_BLUE = 0x0A84FF;
constexpr uint32_t APPLE_BLUE_BRIGHT = 0x5CB8FF;
constexpr uint32_t APPLE_GREEN = 0x30D158;
constexpr uint32_t APPLE_ORANGE = 0xFF9F0A;
constexpr uint32_t APPLE_CYAN = 0x3CD3FE;
constexpr uint32_t APPLE_INDIGO = 0x7D8BFF;
constexpr uint32_t APPLE_LABEL = 0xF5F5F7;
constexpr uint32_t APPLE_SECONDARY = 0xEBEBF5;
constexpr uint32_t APPLE_GRAY = 0x8E8E93;

} // namespace

HudWindow::HudWindow() {
    configPath_ = get_exe_dir() + L"\\AgentPulse.ini";
}

HudWindow::~HudWindow() {
    stop_poller();
    remove_tray_icon();
    hide_tooltip();
    if (tooltipHwnd_ && IsWindow(tooltipHwnd_)) {
        DestroyWindow(tooltipHwnd_);
        tooltipHwnd_ = nullptr;
    }
    if (tipMemDc_ && tipOldBmp_) { SelectObject(tipMemDc_, tipOldBmp_); tipOldBmp_ = nullptr; }
    if (tipDibBmp_) { DeleteObject(tipDibBmp_); tipDibBmp_ = nullptr; }
    if (tipMemDc_) { DeleteDC(tipMemDc_); tipMemDc_ = nullptr; }
    release_dib();
    release_d2d();
    if (trayIcon_) {
        DestroyIcon(trayIcon_);
        trayIcon_ = nullptr;
    }
}

bool HudWindow::init_d2d() {
    if (d2dFactory_ && d2dRt_ && dwriteFactory_) return true;

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2dFactory_))) {
        return false;
    }
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f,
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);

    if (FAILED(d2dFactory_->CreateDCRenderTarget(&props, &d2dRt_))) {
        release_d2d();
        return false;
    }
    d2dRt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    d2dRt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&dwriteFactory_)))) {
        release_d2d();
        return false;
    }
    codexGeo_ = icons::build_path_geometry(d2dFactory_, icons::CODEX_PATH, D2D1_FILL_MODE_ALTERNATE);
    agyGeo_ = icons::build_path_geometry(d2dFactory_, icons::ANTIGRAVITY_PATH, D2D1_FILL_MODE_WINDING);
    claudeGeo_ = icons::build_path_geometry(d2dFactory_, icons::CLAUDE_PATH, D2D1_FILL_MODE_WINDING);
    rebuild_text_formats();
    return true;
}

void HudWindow::release_text_formats() {
    safe_release(tfBrand_);
    safe_release(tfHeaderPill_);
    safe_release(tfTitle_);
    safe_release(tfStatus_);
    safe_release(tfSub_);
    safe_release(tfSubRight_);
    safe_release(tfBadge_);
    safe_release(tfCenter_);
    safe_release(tfTooltip_);
    lastFormatScale_ = 0.0f;
}

void HudWindow::release_d2d() {
    release_text_formats();
    safe_release(codexGeo_);
    safe_release(agyGeo_);
    safe_release(claudeGeo_);
    safe_release(d2dRt_);
    safe_release(dwriteFactory_);
    safe_release(d2dFactory_);
}

void HudWindow::rebuild_text_formats() {
    if (!dwriteFactory_) return;
    float effScale = dpiScale_ * (static_cast<float>(cfg_.fontScalePct) / 100.0f);
    if (std::fabs(effScale - lastFormatScale_) < 0.005f && tfTitle_) return;

    release_text_formats();
    lastFormatScale_ = effScale;

    // Segoe UI renders crisp SF-Pro-like Latin/numerals and DirectWrite falls back to Microsoft YaHei UI for CJK
    auto makeFmt = [&](float px, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align,
                       bool trimEllipsis) -> IDWriteTextFormat* {
        IDWriteTextFormat* tf = nullptr;
        if (FAILED(dwriteFactory_->CreateTextFormat(
                L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, px * effScale, L"zh-CN", &tf))) {
            return nullptr;
        }
        tf->SetTextAlignment(align);
        tf->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        tf->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (trimEllipsis) {
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            IDWriteInlineObject* ell = nullptr;
            if (SUCCEEDED(dwriteFactory_->CreateEllipsisTrimmingSign(tf, &ell)) && ell) {
                tf->SetTrimming(&tr, ell);
                ell->Release();
            }
        }
        return tf;
    };

    // Apple HIG macOS readable type ramp (13-15pt standard, never cramped <11px!)
    tfBrand_      = makeFmt(14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    tfHeaderPill_ = makeFmt(12.5f, DWRITE_FONT_WEIGHT_MEDIUM,    DWRITE_TEXT_ALIGNMENT_CENTER,  false);
    tfTitle_      = makeFmt(15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    tfStatus_     = makeFmt(13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, false);
    tfSub_        = makeFmt(12.6f, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_LEADING, true);
    tfSubRight_   = makeFmt(12.2f, DWRITE_FONT_WEIGHT_MEDIUM,    DWRITE_TEXT_ALIGNMENT_TRAILING, true);
    tfBadge_      = makeFmt(12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    tfCenter_     = makeFmt(13.0f, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_CENTER,  false);
    tfTooltip_    = makeFmt(12.2f, DWRITE_FONT_WEIGHT_MEDIUM,    DWRITE_TEXT_ALIGNMENT_LEADING, false);
    if (tfTooltip_) {
        tfTooltip_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        tfTooltip_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
}

void HudWindow::load_config() {
    const wchar_t* sec = L"AgentPulse";
    constexpr int POS_UNSET = -99999;
    cfg_.posX = GetPrivateProfileIntW(sec, L"PosX", POS_UNSET, configPath_.c_str());
    cfg_.posY = GetPrivateProfileIntW(sec, L"PosY", POS_UNSET, configPath_.c_str());
    cfg_.customWidth = std::clamp<int>(GetPrivateProfileIntW(sec, L"CustomWidth", 520, configPath_.c_str()), 220, 920);
    cfg_.opacity = std::clamp<int>(GetPrivateProfileIntW(sec, L"Opacity", 224, configPath_.c_str()), 110, 250);
    cfg_.alwaysOnTop = GetPrivateProfileIntW(sec, L"AlwaysOnTop", 1, configPath_.c_str()) != 0;
    // Never boot locked in click-through mode so restarting the app is always interactive
    cfg_.clickThrough = false;
    cfg_.collapsed = GetPrivateProfileIntW(sec, L"Collapsed", 0, configPath_.c_str()) != 0;
    cfg_.showRecent = GetPrivateProfileIntW(sec, L"ShowRecent", 0, configPath_.c_str()) != 0;
    cfg_.includeVscode = GetPrivateProfileIntW(sec, L"IncludeVscode", 1, configPath_.c_str()) != 0;
    cfg_.soundAlert = GetPrivateProfileIntW(sec, L"SoundAlert", 1, configPath_.c_str()) != 0;
    cfg_.nativeNotify = GetPrivateProfileIntW(sec, L"NativeNotify", 1, configPath_.c_str()) != 0;
    cfg_.showCodex = GetPrivateProfileIntW(sec, L"ShowCodex", 1, configPath_.c_str()) != 0;
    cfg_.showAntigravity = GetPrivateProfileIntW(sec, L"ShowAntigravity", 1, configPath_.c_str()) != 0;
    cfg_.showClaude = GetPrivateProfileIntW(sec, L"ShowClaude", 1, configPath_.c_str()) != 0;
    cfg_.activeOnly = GetPrivateProfileIntW(sec, L"ActiveOnly", 0, configPath_.c_str()) != 0;
    cfg_.stallThresholdSec = std::max(30, static_cast<int>(GetPrivateProfileIntW(sec, L"StallThresholdSec", 180, configPath_.c_str())));
    cfg_.fontScalePct = std::clamp<int>(GetPrivateProfileIntW(sec, L"FontScalePct", 100, configPath_.c_str()), 75, 150);
    cfg_.langMode = std::clamp<int>(GetPrivateProfileIntW(sec, L"LangMode", 0, configPath_.c_str()), 0, 2);

    customOrder_.clear();
    wchar_t orderBuf[4096]{};
    DWORD n = GetPrivateProfileStringW(sec, L"TaskOrder", L"", orderBuf, 4096, configPath_.c_str());
    if (n > 0) {
        std::wstring raw(orderBuf, n);
        size_t pos = 0;
        while (pos < raw.size()) {
            size_t bar = raw.find(L'|', pos);
            std::wstring item = (bar == std::wstring::npos) ? raw.substr(pos) : raw.substr(pos, bar - pos);
            if (!item.empty()) customOrder_.push_back(item);
            if (bar == std::wstring::npos) break;
            pos = bar + 1;
        }
    }

    mutedTasks_.clear();
    wchar_t muteBuf[4096]{};
    DWORD mn = GetPrivateProfileStringW(sec, L"MutedTasks", L"", muteBuf, 4096, configPath_.c_str());
    if (mn > 0) {
        std::wstring raw(muteBuf, mn);
        size_t pos = 0;
        while (pos < raw.size()) {
            size_t bar = raw.find(L'|', pos);
            std::wstring item = (bar == std::wstring::npos) ? raw.substr(pos) : raw.substr(pos, bar - pos);
            if (!item.empty()) mutedTasks_.insert(item);
            if (bar == std::wstring::npos) break;
            pos = bar + 1;
        }
    }
}

void HudWindow::save_config() {
    const wchar_t* sec = L"AgentPulse";
    auto wr = [&](const wchar_t* key, int val) {
        std::wstring s = std::to_wstring(val);
        WritePrivateProfileStringW(sec, key, s.c_str(), configPath_.c_str());
    };
    wr(L"PosX", cfg_.posX);
    wr(L"PosY", cfg_.posY);
    wr(L"CustomWidth", cfg_.customWidth);
    wr(L"Opacity", cfg_.opacity);
    wr(L"AlwaysOnTop", cfg_.alwaysOnTop ? 1 : 0);
    wr(L"ClickThrough", cfg_.clickThrough ? 1 : 0);
    wr(L"Collapsed", cfg_.collapsed ? 1 : 0);
    wr(L"ShowRecent", cfg_.showRecent ? 1 : 0);
    wr(L"IncludeVscode", cfg_.includeVscode ? 1 : 0);
    wr(L"SoundAlert", cfg_.soundAlert ? 1 : 0);
    wr(L"NativeNotify", cfg_.nativeNotify ? 1 : 0);
    wr(L"ShowCodex", cfg_.showCodex ? 1 : 0);
    wr(L"ShowAntigravity", cfg_.showAntigravity ? 1 : 0);
    wr(L"ShowClaude", cfg_.showClaude ? 1 : 0);
    wr(L"ActiveOnly", cfg_.activeOnly ? 1 : 0);
    wr(L"StallThresholdSec", cfg_.stallThresholdSec);
    wr(L"FontScalePct", cfg_.fontScalePct);
    wr(L"LangMode", cfg_.langMode);

    std::wstring orderStr;
    size_t cap = std::min<size_t>(customOrder_.size(), 48);
    for (size_t i = 0; i < cap; ++i) {
        if (!orderStr.empty()) orderStr += L"|";
        orderStr += customOrder_[i];
    }
    WritePrivateProfileStringW(sec, L"TaskOrder", orderStr.c_str(), configPath_.c_str());

    std::wstring muteStr;
    size_t mcount = 0;
    for (const auto& id : mutedTasks_) {
        if (mcount >= 64) break;
        if (!muteStr.empty()) muteStr += L"|";
        muteStr += id;
        ++mcount;
    }
    WritePrivateProfileStringW(sec, L"MutedTasks", muteStr.c_str(), configPath_.c_str());
}

bool HudWindow::is_autostart_enabled() const {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0, cb = 0;
    bool exists = (RegQueryValueExW(hKey, L"AgentPulse", nullptr, &type, nullptr, &cb) == ERROR_SUCCESS);
    RegCloseKey(hKey);
    return exists;
}

void HudWindow::set_autostart(bool enable) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return;
    }
    if (enable) {
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring val = std::wstring(L"\"") + exePath + L"\"";
        RegSetValueExW(hKey, L"AgentPulse", 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(val.c_str()),
                       static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(hKey, L"AgentPulse");
    }
    RegCloseKey(hKey);
}

bool HudWindow::create_desktop_shortcut() {
    PWSTR desktopDir = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktopDir)) || !desktopDir) {
        return false;
    }
    std::wstring lnkPath = std::wstring(desktopDir) + L"\\AgentPulse.lnk";
    CoTaskMemFree(desktopDir);

    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring exeDir = get_exe_dir();

    IShellLinkW* psl = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IShellLinkW, reinterpret_cast<void**>(&psl));
    if (FAILED(hr) || !psl) return false;

    psl->SetPath(exePath);
    psl->SetWorkingDirectory(exeDir.c_str());
    psl->SetIconLocation(exePath, 0);
    psl->SetDescription(L"AgentPulse - AI Coding CLI Monitor HUD");

    bool ok = false;
    IPersistFile* ppf = nullptr;
    if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&ppf))) && ppf) {
        ok = SUCCEEDED(ppf->Save(lnkPath.c_str(), TRUE));
        ppf->Release();
    }
    psl->Release();
    return ok;
}

void HudWindow::show_tray_balloon(const std::wstring& title, const std::wstring& body, DWORD infoFlags) {
    if (!trayAdded_ || !hwnd_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = 1;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = infoFlags;
    wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, body.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

bool HudWindow::create(HINSTANCE hInst) {
    hInst_ = hInst;
    load_config();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &HudWindow::wnd_proc;
    wc.hInstance = hInst_;
    wc.hIcon = static_cast<HICON>(LoadImageW(hInst_, MAKEINTRESOURCEW(101), IMAGE_ICON, 0, 0,
                                             LR_DEFAULTSIZE | LR_SHARED));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hInst_, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                               LR_SHARED));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"AgentPulseHudWindow";
    if (!RegisterClassExW(&wc)) return false;

    DWORD exStyle = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    if (cfg_.alwaysOnTop) exStyle |= WS_EX_TOPMOST;
    if (cfg_.clickThrough) exStyle |= WS_EX_TRANSPARENT;

    hwnd_ = CreateWindowExW(
        exStyle,
        L"AgentPulseHudWindow",
        L"AgentPulse",
        WS_POPUP,
        0, 0, 450, 120,
        nullptr, nullptr, hInst_, this);

    if (!hwnd_) return false;

    UINT dpi = GetDpiForWindow(hwnd_);
    dpiScale_ = (dpi > 0) ? (static_cast<float>(dpi) / 96.0f) : 1.0f;

    if (!init_d2d()) return false;

    compute_layout();

    // Multi-monitor safe bounds check (supports negative coordinates on left/top monitors!)
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    bool posInvalid = (cfg_.posX == -99999 || cfg_.posY == -99999 ||
                       cfg_.posX < vx - width_ + 60 || cfg_.posX > vx + vw - 60 ||
                       cfg_.posY < vy || cfg_.posY > vy + vh - 30);
    if (posInvalid) {
        RECT wa{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        cfg_.posX = wa.right - width_ - static_cast<int>(20 * dpiScale_);
        cfg_.posY = wa.top + static_cast<int>(20 * dpiScale_);
    }

    HWND zAfter = cfg_.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST;
    SetWindowPos(hwnd_, zAfter, cfg_.posX, cfg_.posY, width_, height_,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);

    // Register global hotkeys & Explorer restart notification
    RegisterHotKey(hwnd_, HOTKEY_TOGGLE_VIS, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'H');
    RegisterHotKey(hwnd_, HOTKEY_TOGGLE_CT,  MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'T');
    RegisterHotKey(hwnd_, HOTKEY_TOGGLE_PIN, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'P');
    for (int i = 0; i < 9; ++i) {
        RegisterHotKey(hwnd_, HOTKEY_TASK_BASE + i, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, '1' + i);
    }
    msgTaskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");

    setup_tray_icon();
    setup_tooltip();
    sample_sys_metrics();
    update_layout_and_render();
    start_poller();
    return true;
}

void HudWindow::start_poller() {
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    wakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    running_.store(true);

    pollerThread_ = std::thread([this]() {
        AgentTracker tracker;
        HANDLE handles[2] = {stopEvent_, wakeEvent_};
        while (running_.load()) {
            AppConfig cfgCopy;
            {
                std::lock_guard<std::mutex> lk(snapMutex_);
                cfgCopy = cfg_;
            }
            PollSnapshot snap = tracker.poll(cfgCopy);
            {
                std::lock_guard<std::mutex> lk(snapMutex_);
                pendingSnap_ = std::move(snap);
            }
            if (hwnd_ && IsWindow(hwnd_)) {
                PostMessageW(hwnd_, WM_APP_SNAPSHOT, 0, 0);
            }
            DWORD waitRes = WaitForMultipleObjects(2, handles, FALSE, 1500);
            if (waitRes == WAIT_OBJECT_0) break;
        }
    });
}

void HudWindow::stop_poller() {
    running_.store(false);
    if (stopEvent_) SetEvent(stopEvent_);
    if (pollerThread_.joinable()) pollerThread_.join();
    if (stopEvent_) { CloseHandle(stopEvent_); stopEvent_ = nullptr; }
    if (wakeEvent_) { CloseHandle(wakeEvent_); wakeEvent_ = nullptr; }
}

void HudWindow::trigger_poll_now() {
    if (wakeEvent_) SetEvent(wakeEvent_);
}

HICON HudWindow::create_tray_icon(bool hasWaiting, bool hasRunning) {
    constexpr int S = 32;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = S;
    bi.bmiHeader.biHeight = -S;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC scr = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(scr);
    HBITMAP colorBmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HBITMAP old = static_cast<HBITMAP>(SelectObject(dc, colorBmp));
    if (bits) ZeroMemory(bits, S * S * 4);

    if (d2dRt_) {
        RECT r{0, 0, S, S};
        if (SUCCEEDED(d2dRt_->BindDC(dc, &r))) {
            d2dRt_->BeginDraw();
            d2dRt_->Clear(D2D1::ColorF(0, 0, 0, 0));

            ID2D1SolidColorBrush* br = nullptr;
            if (SUCCEEDED(d2dRt_->CreateSolidColorBrush(rgba(28, 30, 38, 1.0f), &br))) {
                D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(1.0f, 1.0f, 31.0f, 31.0f), 8.0f, 8.0f);
                d2dRt_->FillRoundedRectangle(rr, br);
                br->SetColor(rgba(255, 255, 255, 0.22f));
                d2dRt_->DrawRoundedRectangle(rr, br, 1.2f);

                uint32_t dotHex = hasWaiting ? APPLE_ORANGE : (hasRunning ? APPLE_GREEN : APPLE_BLUE);
                br->SetColor(hex_col(dotHex, 0.30f));
                d2dRt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(16.0f, 16.0f), 10.0f, 10.0f), br);
                br->SetColor(hex_col(dotHex, 1.0f));
                d2dRt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(16.0f, 16.0f), 6.0f, 6.0f), br);
                br->Release();
            }
            d2dRt_->EndDraw();
        }
    }

    SelectObject(dc, old);
    HBITMAP maskBmp = CreateBitmap(S, S, 1, 1, nullptr);

    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = colorBmp;
    ii.hbmMask = maskBmp;
    HICON hIcon = CreateIconIndirect(&ii);

    DeleteObject(maskBmp);
    DeleteObject(colorBmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, scr);
    return hIcon;
}

void HudWindow::setup_tray_icon() {
    trayIcon_ = create_tray_icon(false, false);
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = trayIcon_;
    wcscpy_s(nid.szTip, L"AgentPulse - Codex / Antigravity / Claude Code 监控");
    trayAdded_ = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);
    lastTrayState_ = 0;
}

void HudWindow::remove_tray_icon() {
    if (!trayAdded_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    trayAdded_ = false;
}

void HudWindow::update_tray_icon_and_tip() {
    if (!trayAdded_) return;
    int st = (snapshot_.waitingCount > 0) ? 2 : (snapshot_.runningCount > 0 ? 1 : 0);
    if (st != lastTrayState_) {
        HICON next = create_tray_icon(st == 2, st == 1);
        if (next) {
            if (trayIcon_) DestroyIcon(trayIcon_);
            trayIcon_ = next;
            lastTrayState_ = st;
        }
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_TIP;
    nid.hIcon = trayIcon_;

    const bool zh = resolve_is_chinese(cfg_.langMode);
    std::wstring tip = L"AgentPulse · ";
    if (snapshot_.waitingCount > 0) {
        tip += std::to_wstring(snapshot_.waitingCount) + tr(zh, L" 待确认, ", L" waiting, ");
    }
    tip += std::to_wstring(snapshot_.runningCount) + tr(zh, L" 运行中, ", L" running, ") +
           std::to_wstring(snapshot_.tasks.size()) + tr(zh, L" 总任务", L" total");
    wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void HudWindow::setup_tooltip() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = hInst_;
    wc.lpszClassName = L"AgentPulseTooltipWindow";
    RegisterClassExW(&wc);

    tooltipHwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
        L"AgentPulseTooltipWindow",
        L"",
        WS_POPUP,
        0, 0, 120, 30,
        nullptr, nullptr, hInst_, nullptr);
}

void HudWindow::hide_tooltip() {
    if (tooltipTimerActive_ && hwnd_) {
        KillTimer(hwnd_, TIMER_TOOLTIP);
        tooltipTimerActive_ = false;
    }
    if (tooltipVisible_ && tooltipHwnd_) {
        ShowWindow(tooltipHwnd_, SW_HIDE);
        tooltipVisible_ = false;
    }
}

void HudWindow::schedule_tooltip() {
    if (!tooltipHwnd_ || !hwnd_) return;
    std::wstring next;
    RECT btnRect{};
    bool useBtnAnchor = false;

    const bool zh = resolve_is_chinese(cfg_.langMode);
    if (hoverBtn_ == 1) {
        next = cfg_.alwaysOnTop
            ? tr(zh, L"已钉在最前 · 点击取消置顶 (Ctrl+Alt+P)", L"Pinned on top · Click to unpin (Ctrl+Alt+P)")
            : tr(zh, L"未置顶 · 点击钉在窗口最前 (Ctrl+Alt+P)", L"Not pinned · Click to pin on top (Ctrl+Alt+P)");
        btnRect = btnPin_;
        useBtnAnchor = true;
    } else if (hoverBtn_ == 2) {
        next = cfg_.clickThrough
            ? tr(zh, L"鼠标穿透已开启 (Ctrl+Alt+T 关闭)", L"Click-through active (Ctrl+Alt+T to disable)")
            : tr(zh, L"鼠标穿透模式 · 点击开启 (Ctrl+Alt+T)", L"Click-through mode · Click to enable (Ctrl+Alt+T)");
        btnRect = btnClickThrough_;
        useBtnAnchor = true;
    } else if (hoverBtn_ == 3) {
        next = cfg_.collapsed ? tr(zh, L"展开任务列表", L"Expand task list")
                              : tr(zh, L"折叠为单行胶囊条", L"Collapse to compact bar");
        btnRect = btnCollapse_;
        useBtnAnchor = true;
    } else if (hoverBtn_ == 4) {
        next = tr(zh, L"隐藏到托盘 (Ctrl+Alt+H)", L"Hide to tray (Ctrl+Alt+H)");
        btnRect = btnHide_;
        useBtnAnchor = true;
    } else if (hoverRow_ >= 0 && hoverRow_ < static_cast<int>(snapshot_.tasks.size())) {
        const auto& t = snapshot_.tasks[static_cast<size_t>(hoverRow_)];
        if (t.targetHwnd) {
            next = tr(zh, L"点击切回此终端标签页", L"Click to switch to this terminal tab");
            if (!t.windowHint.empty()) next += L" (" + t.windowHint + L")";
            if (visibleTaskCount_ > 1) {
                next += tr(zh, L" · 上下拖拽可排序", L" · Drag up/down to reorder");
            }
        } else if (visibleTaskCount_ > 1) {
            next = tr(zh, L"上下拖拽可调整卡片顺序", L"Drag up/down to reorder cards");
        }
        if (is_task_muted(t.id)) {
            if (!next.empty()) next += L"\n";
            next += tr(zh, L"已静音此任务通知", L"Alerts muted for this task");
        }
        if (t.maybeStalled) {
            if (!next.empty()) next += L"\n";
            next += tr(zh, L"⚠ 长时间无新输出，建议点开检查", L"⚠ No new output for a while, click to inspect");
        }
        if (!t.subagents.empty()) {
            if (!next.empty()) next += L"\n";
            next += zh
                ? (L"子代理进度 (" + std::to_wstring(t.subagentCount) + L" 运行 / 共 " + std::to_wstring(t.totalSubagents) + L")：")
                : (L"Subagents (" + std::to_wstring(t.subagentCount) + L" active / " + std::to_wstring(t.totalSubagents) + L" total):");
            int shown = 0;
            for (const auto& sa : t.subagents) {
                if (shown >= 6) {
                    int rem = static_cast<int>(t.subagents.size()) - shown;
                    next += zh ? (L"\n  … 另有 " + std::to_wstring(rem) + L" 个子代理")
                               : (L"\n  … +" + std::to_wstring(rem) + L" more subagents");
                    break;
                }
                next += L"\n  ";
                if (sa.waiting) next += L"◉ " + sa.name + tr(zh, L" · 待确认", L" · Waiting");
                else if (sa.running) next += L"● " + sa.name + tr(zh, L" · 运行中", L" · Running");
                else next += L"○ " + sa.name + tr(zh, L" · 已完成", L" · Done");
                ++shown;
            }
        }
    }

    if (next.empty()) {
        tooltipText_.clear();
        hide_tooltip();
        return;
    }

    bool textChanged = (next != tooltipText_);
    tooltipText_ = next;

    if (useBtnAnchor) {
        POINT pt{(btnRect.left + btnRect.right) / 2, btnRect.bottom};
        ClientToScreen(hwnd_, &pt);
        tooltipAnchorScreen_ = {pt.x, pt.y + static_cast<int>(8 * dpiScale_)};
    } else {
        POINT cur{};
        GetCursorPos(&cur);
        tooltipAnchorScreen_ = {cur.x, cur.y + static_cast<int>(22 * dpiScale_)};
    }

    if (tooltipVisible_) {
        if (textChanged || useBtnAnchor) show_tooltip_now();
    } else {
        // Snappy 160ms hover delay for buttons, 420ms for task rows
        UINT delay = useBtnAnchor ? 160 : 420;
        SetTimer(hwnd_, TIMER_TOOLTIP, delay, nullptr);
        tooltipTimerActive_ = true;
    }
}

void HudWindow::show_tooltip_now() {
    if (!tooltipHwnd_ || !d2dRt_ || !dwriteFactory_ || tooltipText_.empty()) return;
    if (tooltipTimerActive_ && hwnd_) {
        KillTimer(hwnd_, TIMER_TOOLTIP);
        tooltipTimerActive_ = false;
    }
    rebuild_text_formats();
    if (!tfTooltip_) return;

    const float s = dpiScale_ * (static_cast<float>(cfg_.fontScalePct) / 100.0f);

    // Measure exact multi-line text bounds with DirectWrite
    float textW = 120.0f * s;
    float textH = 18.0f * s;
    IDWriteTextLayout* layout = nullptr;
    if (SUCCEEDED(dwriteFactory_->CreateTextLayout(
            tooltipText_.c_str(), static_cast<UINT32>(tooltipText_.size()),
            tfTooltip_, 360.0f * s, 260.0f * s, &layout)) && layout) {
        DWRITE_TEXT_METRICS tm{};
        if (SUCCEEDED(layout->GetMetrics(&tm))) {
            textW = tm.widthIncludingTrailingWhitespace;
            textH = tm.height;
        }
        layout->Release();
    }

    int padX = static_cast<int>(std::lround(12.0f * s));
    int padY = static_cast<int>(std::lround(7.0f * s));
    int w = static_cast<int>(std::ceil(textW)) + padX * 2 + 4;
    int h = static_cast<int>(std::ceil(textH)) + padY * 2 + 4;
    w = std::clamp(w, 60, 440);
    h = std::clamp(h, 24, 280);

    if (w != tipDibW_ || h != tipDibH_ || !tipMemDc_ || !tipDibBmp_) {
        if (tipMemDc_ && tipOldBmp_) { SelectObject(tipMemDc_, tipOldBmp_); tipOldBmp_ = nullptr; }
        if (tipDibBmp_) { DeleteObject(tipDibBmp_); tipDibBmp_ = nullptr; }
        if (tipMemDc_) { DeleteDC(tipMemDc_); tipMemDc_ = nullptr; }

        HDC scr = GetDC(nullptr);
        tipMemDc_ = CreateCompatibleDC(scr);
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        tipDibBmp_ = CreateDIBSection(tipMemDc_, &bi, DIB_RGB_COLORS, &tipDibBits_, nullptr, 0);
        tipOldBmp_ = static_cast<HBITMAP>(SelectObject(tipMemDc_, tipDibBmp_));
        ReleaseDC(nullptr, scr);
        tipDibW_ = w;
        tipDibH_ = h;
    }

    if (!tipMemDc_ || !tipDibBits_) return;
    ZeroMemory(tipDibBits_, static_cast<size_t>(w) * static_cast<size_t>(h) * 4);

    RECT bindRc{0, 0, w, h};
    if (SUCCEEDED(d2dRt_->BindDC(tipMemDc_, &bindRc))) {
        d2dRt_->BeginDraw();
        d2dRt_->Clear(D2D1::ColorF(0, 0, 0, 0));

        float rad = 9.0f * s;
        ID2D1SolidColorBrush* br = nullptr;
        if (SUCCEEDED(d2dRt_->CreateSolidColorBrush(rgba(22, 24, 32, 0.95f), &br)) && br) {
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
                D2D1::RectF(1.0f, 1.0f, static_cast<float>(w) - 1.0f, static_cast<float>(h) - 1.0f),
                rad, rad);
            d2dRt_->FillRoundedRectangle(rr, br);

            // Outer dark contour + inner Apple glass rim
            br->SetColor(rgba(0, 0, 0, 0.55f));
            d2dRt_->DrawRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(0.5f, 0.5f, static_cast<float>(w) - 0.5f, static_cast<float>(h) - 0.5f),
                rad, rad), br, 1.0f);

            br->SetColor(rgba(255, 255, 255, 0.22f));
            d2dRt_->DrawRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(1.5f, 1.5f, static_cast<float>(w) - 1.5f, static_cast<float>(h) - 1.5f),
                rad - 1.0f, rad - 1.0f), br, 1.0f);

            br->SetColor(hex_col(APPLE_LABEL, 0.96f));
            D2D1_RECT_F tr = D2D1::RectF(static_cast<float>(padX), static_cast<float>(padY),
                                         static_cast<float>(w - padX), static_cast<float>(h - padY));
            d2dRt_->DrawTextW(tooltipText_.c_str(), static_cast<UINT32>(tooltipText_.size()),
                              tfTooltip_, tr, br);
            br->Release();
        }
        d2dRt_->EndDraw();
    }

    // Position centered right underneath the hovered button / mouse cursor, clamped to monitor work area
    int tx = tooltipAnchorScreen_.x - w / 2;
    int ty = tooltipAnchorScreen_.y;

    HMONITOR mon = MonitorFromPoint(tooltipAnchorScreen_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi)) {
        if (tx + w > mi.rcWork.right - 6) tx = mi.rcWork.right - w - 6;
        if (tx < mi.rcWork.left + 6) tx = mi.rcWork.left + 6;
        if (ty + h > mi.rcWork.bottom - 6) ty = tooltipAnchorScreen_.y - h - static_cast<int>(38 * dpiScale_);
    }

    POINT ptSrc{0, 0};
    POINT ptDst{tx, ty};
    SIZE sz{w, h};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};

    HDC scr = GetDC(nullptr);
    UpdateLayeredWindow(tooltipHwnd_, scr, &ptDst, &sz, tipMemDc_, &ptSrc, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, scr);

    SetWindowPos(tooltipHwnd_, HWND_TOPMOST, tx, ty, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    tooltipVisible_ = true;
}

void HudWindow::show_context_menu(bool fromTray, int contextRow) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    const bool zh = resolve_is_chinese(cfg_.langMode);

    contextMenuTaskId_.clear();
    quickSwitchTaskIds_.clear();

    // Per-card Mute / Unmute when right-clicking a specific task card
    if (!fromTray && contextRow >= 0 && contextRow < static_cast<int>(snapshot_.tasks.size())) {
        const auto& t = snapshot_.tasks[static_cast<size_t>(contextRow)];
        contextMenuTaskId_ = t.id;
        bool muted = is_task_muted(t.id);
        std::wstring label = muted
            ? tr(zh, L"取消静音此任务", L"Unmute This Task")
            : tr(zh, L"静音此任务通知", L"Mute This Task");
        AppendMenuW(menu, MF_STRING | (muted ? MF_CHECKED : 0), IDM_TOGGLE_MUTE_CARD, label.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }

    // Tray Quick-Switch Menu: list current visible tasks at the top
    if (fromTray && !snapshot_.tasks.empty()) {
        size_t qCount = std::min<size_t>(snapshot_.tasks.size(), 9);
        for (size_t i = 0; i < qCount; ++i) {
            const auto& t = snapshot_.tasks[i];
            quickSwitchTaskIds_.push_back(t.id);
            const wchar_t* glyph = (t.status == TaskStatus::Waiting) ? L"◉ "
                                 : (t.status == TaskStatus::Running) ? L"● "
                                 : L"○ ";
            std::wstring title = !t.summary.empty() ? t.summary : t.projectName;
            title = truncate_text(title, 34);
            std::wstring itemText = std::wstring(glyph) + title;
            if (is_task_muted(t.id)) {
                itemText += tr(zh, L" [静音]", L" [Muted]");
            }
            itemText += L"\tCtrl+Alt+" + std::to_wstring(i + 1);
            AppendMenuW(menu, MF_STRING, IDM_QUICK_SWITCH_BASE + static_cast<UINT>(i), itemText.c_str());
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }

    AppendMenuW(menu, MF_STRING, IDM_TOGGLE_VIS,
                visible_ ? tr(zh, L"隐藏悬浮窗\tCtrl+Alt+H", L"Hide HUD\tCtrl+Alt+H")
                         : tr(zh, L"显示悬浮窗\tCtrl+Alt+H", L"Show HUD\tCtrl+Alt+H"));
    AppendMenuW(menu, MF_STRING | (cfg_.alwaysOnTop ? MF_CHECKED : 0), IDM_TOGGLE_PIN,
                tr(zh, L"置顶钉住窗口\tCtrl+Alt+P", L"Pin Always on Top\tCtrl+Alt+P"));
    AppendMenuW(menu, MF_STRING | (cfg_.clickThrough ? MF_CHECKED : 0), IDM_TOGGLE_CT,
                tr(zh, L"鼠标穿透模式\tCtrl+Alt+T", L"Click-Through Mode\tCtrl+Alt+T"));
    AppendMenuW(menu, MF_STRING | (cfg_.collapsed ? MF_CHECKED : 0), IDM_TOGGLE_COLLAPSE,
                tr(zh, L"折叠为胶囊条", L"Collapse to Bar"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    HMENU filterMenu = CreatePopupMenu();
    AppendMenuW(filterMenu, MF_STRING | (cfg_.showCodex ? MF_CHECKED : 0), IDM_FILTER_CODEX,
                tr(zh, L"显示 Codex", L"Show Codex"));
    AppendMenuW(filterMenu, MF_STRING | (cfg_.showAntigravity ? MF_CHECKED : 0), IDM_FILTER_AGY,
                tr(zh, L"显示 Antigravity", L"Show Antigravity"));
    AppendMenuW(filterMenu, MF_STRING | (cfg_.showClaude ? MF_CHECKED : 0), IDM_FILTER_CLAUDE,
                tr(zh, L"显示 Claude", L"Show Claude"));
    AppendMenuW(filterMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(filterMenu, MF_STRING | (cfg_.activeOnly ? MF_CHECKED : 0), IDM_FILTER_ACTIVE_ONLY,
                tr(zh, L"仅显示活跃 (待确认/运行中)", L"Active Only (Waiting/Running)"));
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(filterMenu), tr(zh, L"筛选任务", L"Filters"));

    HMENU fontMenu = CreatePopupMenu();
    AppendMenuW(fontMenu, MF_STRING | (cfg_.fontScalePct <= 92 ? MF_CHECKED : 0), IDM_FONT_SMALL,
                tr(zh, L"紧凑 (90%)", L"Compact (90%)"));
    AppendMenuW(fontMenu, MF_STRING | (cfg_.fontScalePct > 92 && cfg_.fontScalePct < 108 ? MF_CHECKED : 0), IDM_FONT_MED,
                tr(zh, L"Apple 标准 (100%)", L"Standard (100%)"));
    AppendMenuW(fontMenu, MF_STRING | (cfg_.fontScalePct >= 108 ? MF_CHECKED : 0), IDM_FONT_LARGE,
                tr(zh, L"大号清晰 (115%)", L"Large (115%)"));
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(fontMenu), tr(zh, L"字体大小", L"Font Size"));

    HMENU opMenu = CreatePopupMenu();
    auto addOp = [&](UINT id, const wchar_t* label, int val) {
        UINT fl = MF_STRING | (std::abs(cfg_.opacity - val) <= 10 ? MF_CHECKED : 0);
        AppendMenuW(opMenu, fl, id, label);
    };
    addOp(IDM_OPACITY_95, tr(zh, L"95% (深邃磨砂)", L"95% (Deep Frosted)"), 242);
    addOp(IDM_OPACITY_88, tr(zh, L"88% (Apple 玻璃，默认)", L"88% (Apple Glass, Default)"), 224);
    addOp(IDM_OPACITY_78, tr(zh, L"78% (轻盈半透)", L"78% (Translucent)"), 199);
    addOp(IDM_OPACITY_65, tr(zh, L"65% (通透玻璃)", L"65% (Clear Glass)"), 166);
    addOp(IDM_OPACITY_50, tr(zh, L"50% (极透悬浮)", L"50% (Ultra Clear)"), 128);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(opMenu), tr(zh, L"玻璃透明度", L"Glass Opacity"));

    HMENU langMenu = CreatePopupMenu();
    AppendMenuW(langMenu, MF_STRING | (cfg_.langMode == 0 ? MF_CHECKED : 0), IDM_LANG_AUTO,
                tr(zh, L"跟随系统 (Auto)", L"System Auto"));
    AppendMenuW(langMenu, MF_STRING | (cfg_.langMode == 1 ? MF_CHECKED : 0), IDM_LANG_ZH, L"简体中文");
    AppendMenuW(langMenu, MF_STRING | (cfg_.langMode == 2 ? MF_CHECKED : 0), IDM_LANG_EN, L"English");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(langMenu), tr(zh, L"界面语言 / Language", L"Language"));

    AppendMenuW(menu, MF_STRING | (cfg_.showRecent ? MF_CHECKED : 0), IDM_TOGGLE_RECENT,
                tr(zh, L"保留已关闭的近期会话 (30分钟)", L"Keep Closed Sessions (30 min)"));
    AppendMenuW(menu, MF_STRING | (cfg_.includeVscode ? MF_CHECKED : 0), IDM_TOGGLE_VSCODE,
                tr(zh, L"包含 VS Code Codex 会话", L"Include VS Code Codex Sessions"));
    AppendMenuW(menu, MF_STRING | (cfg_.soundAlert ? MF_CHECKED : 0), IDM_TOGGLE_SOUND,
                tr(zh, L"完成/待确认轻提示音", L"Chime on Done / Waiting"));
    AppendMenuW(menu, MF_STRING | (cfg_.nativeNotify ? MF_CHECKED : 0), IDM_TOGGLE_NOTIFY,
                tr(zh, L"原生托盘气泡通知", L"Tray Balloon Notifications"));
    AppendMenuW(menu, MF_STRING | (is_autostart_enabled() ? MF_CHECKED : 0), IDM_TOGGLE_AUTOSTART,
                tr(zh, L"开机自动启动", L"Launch at Startup"));
    AppendMenuW(menu, MF_STRING, IDM_CREATE_SHORTCUT,
                tr(zh, L"创建桌面快捷方式", L"Create Desktop Shortcut"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_REFRESH, tr(zh, L"立即刷新", L"Refresh Now"));
    AppendMenuW(menu, MF_STRING | (customOrder_.empty() ? MF_GRAYED : 0), IDM_RESET_ORDER,
                tr(zh, L"重置卡片排序 (按打开顺序)", L"Reset Card Order (Launch Order)"));
    AppendMenuW(menu, MF_STRING, IDM_RESET_POS, tr(zh, L"重置位置与默认大小", L"Reset Position & Size"));
    AppendMenuW(menu, MF_STRING | (updateCheckInFlight_.load() ? MF_GRAYED : 0), IDM_CHECK_UPDATE,
                updateCheckInFlight_.load()
                    ? tr(zh, L"正在检查更新…", L"Checking for Updates…")
                    : tr(zh, L"检查更新…", L"Check for Updates…"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, tr(zh, L"退出 AgentPulse", L"Quit AgentPulse"));

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void HudWindow::apply_window_flags() {
    LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    if (cfg_.clickThrough) ex |= WS_EX_TRANSPARENT;
    else ex &= ~WS_EX_TRANSPARENT;
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);

    HWND zAfter = cfg_.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST;
    SetWindowPos(hwnd_, zAfter, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void HudWindow::toggle_visibility() {
    visible_ = !visible_;
    ShowWindow(hwnd_, visible_ ? SW_SHOWNOACTIVATE : SW_HIDE);
    if (visible_) update_layout_and_render();
}

void HudWindow::reset_position() {
    cfg_.customWidth = 520;
    cfg_.fontScalePct = 100;
    compute_layout();
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    cfg_.posX = wa.right - width_ - static_cast<int>(20 * dpiScale_);
    cfg_.posY = wa.top + static_cast<int>(20 * dpiScale_);
    HWND zAfter = cfg_.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST;
    SetWindowPos(hwnd_, zAfter, cfg_.posX, cfg_.posY, width_, height_, SWP_NOACTIVATE);
    save_config();
    update_layout_and_render();
}

void HudWindow::ensure_dib(int w, int h) {
    if (w == dibW_ && h == dibH_ && memDc_ && dibBmp_) return;
    release_dib();

    HDC scr = GetDC(nullptr);
    memDc_ = CreateCompatibleDC(scr);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dibBmp_ = CreateDIBSection(memDc_, &bi, DIB_RGB_COLORS, &dibBits_, nullptr, 0);
    oldBmp_ = static_cast<HBITMAP>(SelectObject(memDc_, dibBmp_));
    ReleaseDC(nullptr, scr);
    dibW_ = w;
    dibH_ = h;
}

void HudWindow::release_dib() {
    if (memDc_ && oldBmp_) {
        SelectObject(memDc_, oldBmp_);
        oldBmp_ = nullptr;
    }
    if (dibBmp_) { DeleteObject(dibBmp_); dibBmp_ = nullptr; }
    if (memDc_) { DeleteDC(memDc_); memDc_ = nullptr; }
    dibBits_ = nullptr;
    dibW_ = 0;
    dibH_ = 0;
}

// Official OpenAI Codex X.com / App Logo: white squircle + violet-blue (#B1A7FF -> #7A9DFF -> #3941FF) blossom with >_
void HudWindow::draw_codex_logo(ID2D1RenderTarget* rt, float x, float y, float size) {
    if (!rt || !codexGeo_) return;

    // White rounded squircle backing (exact Codex app / X avatar style)
    ID2D1SolidColorBrush* bgBr = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(rgba(255, 255, 255, 0.96f), &bgBr)) && bgBr) {
        float rad = size * 0.24f;
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + size, y + size), rad, rad), bgBr);
        bgBr->Release();
    }

    // Inset blossom inside squircle (same proportions as codex-color.svg: 3..21 in 0..24 => 75% scale)
    float pad = size * 0.12f;
    float innerSz = size - pad * 2.0f;
    float k = innerSz / 24.0f;

    D2D1_MATRIX_3X2_F oldXform;
    rt->GetTransform(&oldXform);
    rt->SetTransform(D2D1::Matrix3x2F::Scale(k, k) * D2D1::Matrix3x2F::Translation(x + pad, y + pad) * oldXform);

    D2D1_GRADIENT_STOP stops[3] = {
        {0.0f, hex_col(0xB1A7FF, 1.0f)},
        {0.5f, hex_col(0x7A9DFF, 1.0f)},
        {1.0f, hex_col(0x3941FF, 1.0f)}
    };
    ID2D1GradientStopCollection* stopCol = nullptr;
    ID2D1LinearGradientBrush* grad = nullptr;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 3, &stopCol)) && stopCol) {
        rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(12.0f, 0.0f), D2D1::Point2F(12.0f, 24.0f)),
            stopCol, &grad);
        stopCol->Release();
    }
    if (grad) {
        rt->FillGeometry(codexGeo_, grad);
        grad->Release();
    }
    rt->SetTransform(oldXform);
}

// Official Google Antigravity Logo: subtle glass squircle + vibrant Google 4-color floating arch
void HudWindow::draw_antigravity_logo(ID2D1RenderTarget* rt, float x, float y, float size) {
    if (!rt || !agyGeo_) return;

    ID2D1SolidColorBrush* bgBr = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(rgba(255, 255, 255, 0.11f), &bgBr)) && bgBr) {
        float rad = size * 0.24f;
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(x, y, x + size, y + size), rad, rad);
        rt->FillRoundedRectangle(rr, bgBr);
        bgBr->SetColor(rgba(255, 255, 255, 0.16f));
        rt->DrawRoundedRectangle(rr, bgBr, 0.75f);
        bgBr->Release();
    }

    float pad = size * 0.14f;
    float innerSz = size - pad * 2.0f;
    float k = innerSz / 24.0f;

    D2D1_MATRIX_3X2_F oldXform;
    rt->GetTransform(&oldXform);
    rt->SetTransform(D2D1::Matrix3x2F::Scale(k, k) * D2D1::Matrix3x2F::Translation(x + pad, y + pad) * oldXform);

    D2D1_GRADIENT_STOP stops[4] = {
        {0.00f, hex_col(0x4285F4, 1.0f)}, // Google Blue
        {0.38f, hex_col(0x34A853, 1.0f)}, // Google Green
        {0.70f, hex_col(0xFBBC05, 1.0f)}, // Google Yellow
        {1.00f, hex_col(0xEA4335, 1.0f)}  // Google Red
    };
    ID2D1GradientStopCollection* stopCol = nullptr;
    ID2D1LinearGradientBrush* grad = nullptr;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 4, &stopCol)) && stopCol) {
        rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(2.0f, 22.0f), D2D1::Point2F(22.0f, 2.0f)),
            stopCol, &grad);
        stopCol->Release();
    }
    if (grad) {
        rt->FillGeometry(agyGeo_, grad);
        grad->Release();
    }
    rt->SetTransform(oldXform);
}

// Official Anthropic Claude Logo: warm glass squircle + signature terracotta sunburst (#D97757)
void HudWindow::draw_claude_logo(ID2D1RenderTarget* rt, float x, float y, float size) {
    if (!rt || !claudeGeo_) return;

    ID2D1SolidColorBrush* bgBr = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(hex_col(0xD97757, 0.16f), &bgBr)) && bgBr) {
        float rad = size * 0.24f;
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(x, y, x + size, y + size), rad, rad);
        rt->FillRoundedRectangle(rr, bgBr);
        bgBr->SetColor(hex_col(0xD97757, 0.34f));
        rt->DrawRoundedRectangle(rr, bgBr, 0.75f);
        bgBr->Release();
    }

    float pad = size * 0.14f;
    float innerSz = size - pad * 2.0f;
    float k = innerSz / 24.0f;

    D2D1_MATRIX_3X2_F oldXform;
    rt->GetTransform(&oldXform);
    rt->SetTransform(D2D1::Matrix3x2F::Scale(k, k) * D2D1::Matrix3x2F::Translation(x + pad, y + pad) * oldXform);

    D2D1_GRADIENT_STOP stops[2] = {
        {0.0f, hex_col(0xEE9B7B, 1.0f)},
        {1.0f, hex_col(0xD97757, 1.0f)}
    };
    ID2D1GradientStopCollection* stopCol = nullptr;
    ID2D1LinearGradientBrush* grad = nullptr;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &stopCol)) && stopCol) {
        rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(24.0f, 24.0f)),
            stopCol, &grad);
        stopCol->Release();
    }
    if (grad) {
        rt->FillGeometry(claudeGeo_, grad);
        grad->Release();
    }
    rt->SetTransform(oldXform);
}

// Custom Apple-style SF Symbols vector Pushpin icon (upright filled when pinned, tilted outline when unpinned)
void HudWindow::draw_pushpin_icon(ID2D1RenderTarget* rt, D2D1_RECT_F rc, bool pinned, float alpha) {
    if (!d2dFactory_) return;
    float cx = (rc.left + rc.right) * 0.5f;
    float cy = (rc.top + rc.bottom) * 0.5f;
    float u = (rc.right - rc.left) / 28.0f;

    D2D1_MATRIX_3X2_F oldXform;
    rt->GetTransform(&oldXform);
    if (!pinned) {
        rt->SetTransform(D2D1::Matrix3x2F::Rotation(38.0f, D2D1::Point2F(cx, cy)) * oldXform);
    }

    ID2D1PathGeometry* geo = nullptr;
    if (SUCCEEDED(d2dFactory_->CreatePathGeometry(&geo)) && geo) {
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(geo->Open(&sink)) && sink) {
            // Classic Apple pin silhouette: top cap -> waist -> flared collar
            sink->BeginFigure(D2D1::Point2F(cx - 3.6f * u, cy - 6.8f * u), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(cx + 3.6f * u, cy - 6.8f * u));
            sink->AddLine(D2D1::Point2F(cx + 3.6f * u, cy - 5.0f * u));
            sink->AddLine(D2D1::Point2F(cx + 2.4f * u, cy - 4.4f * u));
            sink->AddLine(D2D1::Point2F(cx + 2.8f * u, cy - 0.6f * u));
            sink->AddLine(D2D1::Point2F(cx + 5.2f * u, cy + 1.4f * u));
            sink->AddLine(D2D1::Point2F(cx + 5.2f * u, cy + 2.8f * u));
            sink->AddLine(D2D1::Point2F(cx - 5.2f * u, cy + 2.8f * u));
            sink->AddLine(D2D1::Point2F(cx - 5.2f * u, cy + 1.4f * u));
            sink->AddLine(D2D1::Point2F(cx - 2.8f * u, cy - 0.6f * u));
            sink->AddLine(D2D1::Point2F(cx - 2.4f * u, cy - 4.4f * u));
            sink->AddLine(D2D1::Point2F(cx - 3.6f * u, cy - 5.0f * u));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            sink->Release();
        }

        ID2D1SolidColorBrush* br = nullptr;
        D2D1_COLOR_F col = pinned ? hex_col(APPLE_BLUE_BRIGHT, alpha) : hex_col(APPLE_SECONDARY, 0.72f * alpha);
        if (SUCCEEDED(rt->CreateSolidColorBrush(col, &br)) && br) {
            if (pinned) {
                rt->FillGeometry(geo, br);
            } else {
                rt->DrawGeometry(geo, br, 1.35f * u);
            }
            // Pin needle pointing straight down
            rt->DrawLine(D2D1::Point2F(cx, cy + 2.8f * u),
                         D2D1::Point2F(cx, cy + 7.6f * u),
                         br, 1.65f * u);
            br->Release();
        }
        geo->Release();
    }

    rt->SetTransform(oldXform);
}

// Vector click-through icon (dashed glass pane with cursor dot)
void HudWindow::draw_ghost_icon(ID2D1RenderTarget* rt, D2D1_RECT_F rc, bool active, float alpha) {
    float cx = (rc.left + rc.right) * 0.5f;
    float cy = (rc.top + rc.bottom) * 0.5f;
    float u = (rc.right - rc.left) / 28.0f;

    ID2D1SolidColorBrush* br = nullptr;
    D2D1_COLOR_F col = active ? hex_col(APPLE_CYAN, alpha) : hex_col(APPLE_SECONDARY, 0.68f * alpha);
    if (FAILED(rt->CreateSolidColorBrush(col, &br)) || !br) return;

    D2D1_ROUNDED_RECT outer = D2D1::RoundedRect(
        D2D1::RectF(cx - 5.6f * u, cy - 5.6f * u, cx + 5.6f * u, cy + 5.6f * u),
        3.0f * u, 3.0f * u);
    rt->DrawRoundedRectangle(outer, br, 1.4f * u);
    if (active) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.3f * u, 2.3f * u), br);
    } else {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.0f * u, 2.0f * u), br, 1.3f * u);
    }
    br->Release();
}

// Vector chevron (collapse / expand)
void HudWindow::draw_chevron_icon(ID2D1RenderTarget* rt, D2D1_RECT_F rc, bool collapsed, float alpha) {
    float cx = (rc.left + rc.right) * 0.5f;
    float cy = (rc.top + rc.bottom) * 0.5f;
    float u = (rc.right - rc.left) / 28.0f;
    float dy = collapsed ? -2.0f * u : 2.0f * u;

    ID2D1SolidColorBrush* br = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(hex_col(APPLE_SECONDARY, 0.72f * alpha), &br)) || !br) return;

    rt->DrawLine(D2D1::Point2F(cx - 4.5f * u, cy + dy), D2D1::Point2F(cx, cy - dy), br, 1.6f * u);
    rt->DrawLine(D2D1::Point2F(cx, cy - dy), D2D1::Point2F(cx + 4.5f * u, cy + dy), br, 1.6f * u);
    br->Release();
}

// Vector close cross
void HudWindow::draw_close_icon(ID2D1RenderTarget* rt, D2D1_RECT_F rc, float alpha) {
    float cx = (rc.left + rc.right) * 0.5f;
    float cy = (rc.top + rc.bottom) * 0.5f;
    float u = (rc.right - rc.left) / 28.0f;
    float d = 4.0f * u;

    ID2D1SolidColorBrush* br = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(hex_col(APPLE_SECONDARY, 0.72f * alpha), &br)) || !br) return;

    rt->DrawLine(D2D1::Point2F(cx - d, cy - d), D2D1::Point2F(cx + d, cy + d), br, 1.55f * u);
    rt->DrawLine(D2D1::Point2F(cx + d, cy - d), D2D1::Point2F(cx - d, cy + d), br, 1.55f * u);
    br->Release();
}

// Crisp vector northeast arrow (↗) indicating clickable window restore
void HudWindow::draw_arrow_icon(ID2D1RenderTarget* rt, float cx, float cy, float size, D2D1_COLOR_F col) {
    ID2D1SolidColorBrush* br = nullptr;
    if (FAILED(rt->CreateSolidColorBrush(col, &br)) || !br) return;
    float h = size * 0.5f;
    rt->DrawLine(D2D1::Point2F(cx - h, cy + h), D2D1::Point2F(cx + h, cy - h), br, 1.45f);
    rt->DrawLine(D2D1::Point2F(cx - h * 0.1f, cy - h), D2D1::Point2F(cx + h, cy - h), br, 1.45f);
    rt->DrawLine(D2D1::Point2F(cx + h, cy - h), D2D1::Point2F(cx + h, cy + h * 0.1f), br, 1.45f);
    br->Release();
}

HudWindow::UiTier HudWindow::current_tier() const {
    if (cfg_.customWidth < 340) return UiTier::Mini;
    if (cfg_.customWidth < 460) return UiTier::Compact;
    if (cfg_.customWidth < 620) return UiTier::Standard;
    return UiTier::Wide;
}

void HudWindow::compute_layout() {
    float s = dpiScale_ * (static_cast<float>(cfg_.fontScalePct) / 100.0f);
    auto sc = [&](float v) -> int { return static_cast<int>(std::lround(v * s)); };

    UiTier tier = current_tier();
    headerHeight_ = (tier == UiTier::Mini) ? sc(38.0f) : sc(46.0f);
    cardGap_ = (tier == UiTier::Mini) ? sc(4.0f) : sc(6.0f);
    cardTopOffset_ = headerHeight_ + sc(6.0f);
    int padBottom = (tier == UiTier::Mini) ? sc(7.0f) : sc(10.0f);

    width_ = std::max(static_cast<int>(std::lround(220.0f * dpiScale_)),
                      static_cast<int>(std::lround(cfg_.customWidth * dpiScale_)));
    visibleTaskCount_ = std::min<int>(static_cast<int>(snapshot_.tasks.size()), MAX_VISIBLE_TASKS);

    cardTops_.clear();
    cardHeights_.clear();
    int curY = cardTopOffset_;
    for (int i = 0; i < visibleTaskCount_; ++i) {
        const auto& t = snapshot_.tasks[static_cast<size_t>(i)];
        int ch = sc(66.0f);
        if (tier == UiTier::Mini) {
            ch = sc(38.0f);
        } else if (tier == UiTier::Compact) {
            ch = sc(58.0f);
        } else if (tier == UiTier::Wide) {
            ch = !t.subagents.empty() ? sc(92.0f) : sc(68.0f);
        }
        cardTops_.push_back(curY);
        cardHeights_.push_back(ch);
        curY += ch + cardGap_;
    }

    if (cfg_.collapsed) {
        height_ = headerHeight_;
    } else if (visibleTaskCount_ == 0) {
        height_ = headerHeight_ + sc(48.0f);
    } else {
        int extraFooter = (static_cast<int>(snapshot_.tasks.size()) > MAX_VISIBLE_TASKS) ? sc(24.0f) : 0;
        height_ = curY - cardGap_ + extraFooter + padBottom;
    }

    // Header toolbar buttons: in Mini tier show compact 24px buttons (Pin, Collapse, Hide) so nothing collides
    int btnSz = (tier == UiTier::Mini) ? sc(24.0f) : sc(28.0f);
    int btnY = (headerHeight_ - btnSz) / 2;
    int btnGap = (tier == UiTier::Mini) ? sc(4.0f) : sc(6.0f);
    int rightEdge = width_ - ((tier == UiTier::Mini) ? sc(8.0f) : sc(12.0f));

    btnHide_     = {rightEdge - btnSz, btnY, rightEdge, btnY + btnSz};
    btnCollapse_ = {btnHide_.left - btnGap - btnSz, btnY, btnHide_.left - btnGap, btnY + btnSz};
    if (tier == UiTier::Mini) {
        btnClickThrough_ = {0, 0, 0, 0}; // Hidden in Mini mode (use Ctrl+Alt+T or right-click menu)
        btnPin_ = {btnCollapse_.left - btnGap - btnSz, btnY, btnCollapse_.left - btnGap, btnY + btnSz};
    } else {
        btnClickThrough_ = {btnCollapse_.left - btnGap - btnSz, btnY, btnCollapse_.left - btnGap, btnY + btnSz};
        btnPin_          = {btnClickThrough_.left - btnGap - btnSz, btnY, btnClickThrough_.left - btnGap, btnY + btnSz};
    }
}

void HudWindow::render_to_dc(HDC hdc, int w, int h) {
    if (!d2dRt_) return;
    rebuild_text_formats();

    RECT rcBind{0, 0, w, h};
    if (FAILED(d2dRt_->BindDC(hdc, &rcBind))) return;

    const float s = dpiScale_ * (static_cast<float>(cfg_.fontScalePct) / 100.0f);
    const float baseAlpha = std::clamp(cfg_.opacity / 255.0f, 0.42f, 0.98f);
    const float outerRadius = 18.0f * s;
    const float cardRadius = 11.0f * s; // Concentric continuous corner: 18 - 7 ≈ 11

    d2dRt_->BeginDraw();
    d2dRt_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    // 1. Apple Liquid Glass Dark Material Background (subtle vertical luminance gradient)
    D2D1_ROUNDED_RECT outerRR = D2D1::RoundedRect(
        D2D1::RectF(1.0f, 1.0f, static_cast<float>(w) - 1.0f, static_cast<float>(h) - 1.0f),
        outerRadius, outerRadius);

    D2D1_GRADIENT_STOP bgStops[2] = {
        {0.0f, rgba(28, 30, 38, baseAlpha)},
        {1.0f, rgba(16, 18, 24, std::min(0.99f, baseAlpha + 0.05f))}
    };
    ID2D1GradientStopCollection* bgStopCol = nullptr;
    ID2D1LinearGradientBrush* bgGrad = nullptr;
    if (SUCCEEDED(d2dRt_->CreateGradientStopCollection(bgStops, 2, &bgStopCol)) && bgStopCol) {
        d2dRt_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, static_cast<float>(h))),
            bgStopCol, &bgGrad);
        bgStopCol->Release();
    }
    if (bgGrad) {
        d2dRt_->FillRoundedRectangle(outerRR, bgGrad);
        bgGrad->Release();
    }

    // Specular Liquid Glass Rim Light (bright top edge fading down) + outer dark hairline for light wallpaper separation
    D2D1_GRADIENT_STOP rimStops[3] = {
        {0.0f, snapshot_.waitingCount > 0 ? hex_col(APPLE_ORANGE, 0.55f) : rgba(255, 255, 255, 0.28f)},
        {0.35f, rgba(255, 255, 255, 0.10f)},
        {1.0f, rgba(255, 255, 255, 0.06f)}
    };
    ID2D1GradientStopCollection* rimStopCol = nullptr;
    ID2D1LinearGradientBrush* rimGrad = nullptr;
    if (SUCCEEDED(d2dRt_->CreateGradientStopCollection(rimStops, 3, &rimStopCol)) && rimStopCol) {
        d2dRt_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, static_cast<float>(h))),
            rimStopCol, &rimGrad);
        rimStopCol->Release();
    }

    ID2D1SolidColorBrush* br = nullptr;
    d2dRt_->CreateSolidColorBrush(rgba(0, 0, 0, 0.50f), &br);

    if (br) {
        // Outer dark hairline
        D2D1_ROUNDED_RECT outerEdge = D2D1::RoundedRect(
            D2D1::RectF(0.5f, 0.5f, static_cast<float>(w) - 0.5f, static_cast<float>(h) - 0.5f),
            outerRadius, outerRadius);
        d2dRt_->DrawRoundedRectangle(outerEdge, br, 1.0f);
    }
    if (rimGrad) {
        D2D1_ROUNDED_RECT innerRim = D2D1::RoundedRect(
            D2D1::RectF(1.5f, 1.5f, static_cast<float>(w) - 1.5f, static_cast<float>(h) - 1.5f),
            outerRadius - 1.0f, outerRadius - 1.0f);
        d2dRt_->DrawRoundedRectangle(innerRim, rimGrad, 1.15f);
        rimGrad->Release();
    }

    if (!br) {
        d2dRt_->EndDraw();
        return;
    }

    // 2. Adaptive Header Bar
    UiTier tier = current_tier();
    float pulse = 0.65f + 0.35f * std::sin(static_cast<float>(pulsePhase_) * 0.35f);
    uint32_t hdrDotHex = (snapshot_.waitingCount > 0) ? APPLE_ORANGE
                       : (snapshot_.runningCount > 0) ? APPLE_GREEN : APPLE_GRAY;
    float dotCx = (tier == UiTier::Mini ? 15.0f : 20.0f) * s;
    float dotCy = headerHeight_ * 0.5f;
    if (snapshot_.runningCount > 0 || snapshot_.waitingCount > 0) {
        br->SetColor(hex_col(hdrDotHex, 0.26f * pulse));
        d2dRt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), 8.0f * s, 8.0f * s), br);
    }
    br->SetColor(hex_col(hdrDotHex, snapshot_.runningCount > 0 ? (0.78f + 0.22f * pulse) : 0.92f));
    d2dRt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), 4.3f * s, 4.3f * s), br);

    // Brand Title (hidden in Mini tier to keep header ultra-clean)
    float pillLeft = 28.0f * s;
    if (tier != UiTier::Mini) {
        br->SetColor(hex_col(APPLE_LABEL, 0.96f));
        D2D1_RECT_F brandRect = D2D1::RectF(34.0f * s, 0.0f, 132.0f * s, static_cast<float>(headerHeight_));
        if (tfBrand_) d2dRt_->DrawTextW(L"AgentPulse", 10, tfBrand_, brandRect, br);
        pillLeft = 128.0f * s;
    }

    // Live Summary Capsule Pill
    const bool zh = resolve_is_chinese(cfg_.langMode);
    std::wstring sumTxt;
    if (snapshot_.waitingCount > 0) sumTxt += std::to_wstring(snapshot_.waitingCount) + tr(zh, L" 待确认", L" waiting");
    if (snapshot_.runningCount > 0) {
        if (!sumTxt.empty()) sumTxt += L" · ";
        sumTxt += std::to_wstring(snapshot_.runningCount) + tr(zh, L" 运行", L" active");
    }
    if (justFinishedCount_ > 0 && snapshot_.waitingCount == 0 && tier != UiTier::Mini) {
        if (!sumTxt.empty()) sumTxt += L" · ";
        sumTxt += std::to_wstring(justFinishedCount_) + tr(zh, L" 刚完成", L" done");
    }
    if (tier == UiTier::Wide && snapshot_.idleCount > 0 && !sumTxt.empty()) {
        sumTxt += L" · " + std::to_wstring(snapshot_.idleCount) + tr(zh, L" 空闲", L" idle");
    }
    if (sumTxt.empty()) {
        sumTxt = snapshot_.tasks.empty()
            ? tr(zh, L"空闲", L"Idle")
            : (std::to_wstring(snapshot_.tasks.size()) + tr(zh, L" 空闲", L" idle"));
    }
    if (cfg_.clickThrough) {
        sumTxt = (tier == UiTier::Mini) ? tr(zh, L"穿透中", L"Pass-thru")
                                        : tr(zh, L"穿透中 · Ctrl+Alt+T 解除", L"Click-through · Ctrl+Alt+T");
    }

    float pillMaxRight = static_cast<float>(btnPin_.left) - 8.0f * s;
    float charEst = zh ? 9.5f : 7.3f;
    float pillW = std::min(pillMaxRight - pillLeft, std::max(54.0f * s, (static_cast<float>(sumTxt.size()) * charEst + 20.0f) * s));
    float pillH = (tier == UiTier::Mini ? 20.0f : 22.0f) * s;
    float pillY = (headerHeight_ - pillH) * 0.5f;
    float nextLeft = pillLeft;
    if (pillW > 36.0f * s) {
        D2D1_RECT_F pillRc = D2D1::RectF(pillLeft, pillY, pillLeft + pillW, pillY + pillH);
        D2D1_ROUNDED_RECT pillRR = D2D1::RoundedRect(pillRc, pillH * 0.5f, pillH * 0.5f);
        uint32_t pillAccent = (snapshot_.waitingCount > 0) ? APPLE_ORANGE
                            : (snapshot_.runningCount > 0) ? APPLE_GREEN : APPLE_SECONDARY;
        br->SetColor(hex_col(pillAccent, snapshot_.runningCount > 0 || snapshot_.waitingCount > 0 ? 0.16f : 0.08f));
        d2dRt_->FillRoundedRectangle(pillRR, br);

        br->SetColor(hex_col(pillAccent, snapshot_.runningCount > 0 || snapshot_.waitingCount > 0 ? 0.96f : 0.70f));
        if (tfHeaderPill_) {
            d2dRt_->DrawTextW(sumTxt.c_str(), static_cast<UINT32>(sumTxt.size()), tfHeaderPill_, pillRc, br);
        }
        nextLeft = pillRc.right + 8.0f * s;
    }

    // Real-time AgentPulse Self Resource Monitor Pill (adapts across Compact / Standard / Wide!)
    float availResW = pillMaxRight - nextLeft;
    if (!cfg_.clickThrough && tier != UiTier::Mini && availResW >= 72.0f * s) {
        wchar_t resBuf[64]{};
        bool compactRes = (availResW < 138.0f * s);
        if (compactRes) {
            swprintf_s(resBuf, L"%.1f%% · %.0fM", selfCpuPct_, selfRamMb_);
        } else {
            swprintf_s(resBuf, L"CPU %.1f%% · %.1f MB", selfCpuPct_, selfRamMb_);
        }
        std::wstring resTxt(resBuf);
        float resW = std::min(availResW, compactRes ? (94.0f * s) : (152.0f * s));
        D2D1_RECT_F resRc = D2D1::RectF(nextLeft, pillY, nextLeft + resW, pillY + pillH);
        D2D1_ROUNDED_RECT resRR = D2D1::RoundedRect(resRc, pillH * 0.5f, pillH * 0.5f);

        bool warn = (selfCpuPct_ >= 8.0 || selfRamMb_ >= 80.0);
        uint32_t resCol = warn ? APPLE_ORANGE : APPLE_SECONDARY;
        br->SetColor(warn ? hex_col(resCol, 0.15f) : rgba(255, 255, 255, 0.055f));
        d2dRt_->FillRoundedRectangle(resRR, br);
        br->SetColor(warn ? hex_col(resCol, 0.30f) : rgba(255, 255, 255, 0.09f));
        d2dRt_->DrawRoundedRectangle(resRR, br, 0.8f);

        br->SetColor(hex_col(resCol, warn ? 0.96f : 0.78f));
        if (tfHeaderPill_) {
            d2dRt_->DrawTextW(resTxt.c_str(), static_cast<UINT32>(resTxt.size()), tfHeaderPill_, resRc, br);
        }
    }

    // Header circular Apple-style glass toolbar buttons
    auto drawBtnBg = [&](const RECT& r, int id, bool active, uint32_t accentHex) -> D2D1_RECT_F {
        D2D1_RECT_F rf = D2D1::RectF(static_cast<float>(r.left), static_cast<float>(r.top),
                                     static_cast<float>(r.right), static_cast<float>(r.bottom));
        float rad = (rf.bottom - rf.top) * 0.5f;
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rf, rad, rad);

        if (active) {
            br->SetColor(hex_col(accentHex, hoverBtn_ == id ? 0.34f : 0.24f));
            d2dRt_->FillRoundedRectangle(rr, br);
            br->SetColor(hex_col(accentHex, 0.52f));
            d2dRt_->DrawRoundedRectangle(rr, br, 1.0f);
        } else if (hoverBtn_ == id) {
            br->SetColor(rgba(255, 255, 255, 0.14f));
            d2dRt_->FillRoundedRectangle(rr, br);
        } else {
            br->SetColor(rgba(255, 255, 255, 0.05f));
            d2dRt_->FillRoundedRectangle(rr, br);
        }
        return rf;
    };

    D2D1_RECT_F rPin  = drawBtnBg(btnPin_, 1, cfg_.alwaysOnTop, APPLE_BLUE);
    D2D1_RECT_F rCol  = drawBtnBg(btnCollapse_, 3, false, APPLE_SECONDARY);
    D2D1_RECT_F rHide = drawBtnBg(btnHide_, 4, false, APPLE_SECONDARY);
    draw_pushpin_icon(d2dRt_, rPin, cfg_.alwaysOnTop, 1.0f);
    if (tier != UiTier::Mini) {
        D2D1_RECT_F rGhost = drawBtnBg(btnClickThrough_, 2, cfg_.clickThrough, APPLE_CYAN);
        draw_ghost_icon(d2dRt_, rGhost, cfg_.clickThrough, 1.0f);
    }
    draw_chevron_icon(d2dRt_, rCol, cfg_.collapsed, 1.0f);
    draw_close_icon(d2dRt_, rHide, 1.0f);

    // 3. Task List (Apple grouped concentric glass cards)
    if (!cfg_.collapsed) {
        // Subtle Apple 1px header separator hairline
        br->SetColor(rgba(255, 255, 255, 0.08f));
        d2dRt_->DrawLine(D2D1::Point2F(14.0f * s, static_cast<float>(headerHeight_)),
                         D2D1::Point2F(static_cast<float>(w) - 14.0f * s, static_cast<float>(headerHeight_)),
                         br, 1.0f);

        if (visibleTaskCount_ == 0) {
            br->SetColor(hex_col(APPLE_SECONDARY, 0.58f));
            D2D1_RECT_F emptyRc = D2D1::RectF(16.0f * s, static_cast<float>(headerHeight_ + 4),
                                              static_cast<float>(w) - 16.0f * s, static_cast<float>(h) - 6.0f * s);
            const wchar_t* msg = tr(zh, L"暂无运行中的 Codex / Antigravity / Claude Code",
                                        L"No active Codex / Antigravity / Claude Code sessions");
            if (tfCenter_) d2dRt_->DrawTextW(msg, static_cast<UINT32>(wcslen(msg)), tfCenter_, emptyRc, br);
        } else {
            int64_t nowSec = now_epoch_sec();
            float cardMarginX = (tier == UiTier::Mini ? 7.0f : 10.0f) * s;

            // Count workspacePath occurrences to disambiguate duplicate project cards cleanly
            std::unordered_map<std::wstring, int> wsCount;
            std::unordered_map<std::wstring, int> wsBranchCount;
            for (int wi = 0; wi < visibleTaskCount_; ++wi) {
                const auto& wt = snapshot_.tasks[static_cast<size_t>(wi)];
                if (!wt.workspacePath.empty()) {
                    ++wsCount[wt.workspacePath];
                    if (!wt.gitBranch.empty()) {
                        ++wsBranchCount[wt.workspacePath + L"|" + wt.gitBranch];
                    }
                }
            }

            for (int i = 0; i < visibleTaskCount_; ++i) {
                const auto& t = snapshot_.tasks[static_cast<size_t>(i)];
                float cy = static_cast<float>(cardTops_[static_cast<size_t>(i)]);
                float ch = static_cast<float>(cardHeights_[static_cast<size_t>(i)]);
                D2D1_RECT_F cardRc = D2D1::RectF(cardMarginX, cy, static_cast<float>(w) - cardMarginX, cy + ch);
                D2D1_ROUNDED_RECT cardRR = D2D1::RoundedRect(cardRc, cardRadius, cardRadius);

                bool isHover = (hoverRow_ == i);
                bool isDragged = (reordering_ && draggingRow_ == i);
                bool isWaiting = (t.status == TaskStatus::Waiting);
                bool isRunning = (t.status == TaskStatus::Running);
                ULONGLONG nowMs = GetTickCount64();
                bool isFlashing = false;
                bool flashIsWait = false;
                auto fit = flashAlerts_.find(t.id);
                if (fit != flashAlerts_.end() && fit->second.untilMs > nowMs) {
                    isFlashing = true;
                    flashIsWait = fit->second.isWaiting;
                }
                bool isUnread = (!isRunning && !isWaiting && unreadDone_.count(t.id) > 0);

                // Card surface fill (concentric glass panel + gentle completion/waiting flash + unread tint + drag elevation)
                if (isDragged) {
                    br->SetColor(hex_col(APPLE_BLUE, 0.22f));
                } else if (isWaiting || (isFlashing && flashIsWait)) {
                    float a = isFlashing ? (0.14f + 0.14f * pulse) : (isHover ? 0.22f : 0.14f);
                    br->SetColor(hex_col(APPLE_ORANGE, a));
                } else if (isFlashing && !flashIsWait) {
                    br->SetColor(hex_col(APPLE_GREEN, 0.10f + 0.14f * pulse));
                } else if (isUnread) {
                    br->SetColor(hex_col(APPLE_GREEN, isHover ? 0.14f : 0.085f));
                } else if (isRunning) {
                    br->SetColor(isHover ? rgba(255, 255, 255, 0.11f) : rgba(255, 255, 255, 0.065f));
                } else {
                    br->SetColor(isHover ? rgba(255, 255, 255, 0.10f) : rgba(255, 255, 255, 0.038f));
                }
                d2dRt_->FillRoundedRectangle(cardRR, br);

                // Subtle card border
                if (isDragged) {
                    br->SetColor(hex_col(APPLE_BLUE_BRIGHT, 0.88f));
                    d2dRt_->DrawRoundedRectangle(cardRR, br, 1.8f);
                    // Subtle Apple-style vertical grip indicator on the left edge while dragging
                    float gx = cardRc.left + 4.5f * s;
                    float gMidY = cardRc.top + ch * 0.5f;
                    br->SetColor(hex_col(APPLE_BLUE_BRIGHT, 0.90f));
                    for (int gi = -1; gi <= 1; ++gi) {
                        d2dRt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(gx, gMidY + gi * 4.5f * s), 1.35f * s, 1.35f * s), br);
                    }
                } else if (isWaiting || (isFlashing && flashIsWait)) {
                    br->SetColor(hex_col(APPLE_ORANGE, isFlashing ? (0.45f + 0.40f * pulse) : 0.45f));
                    d2dRt_->DrawRoundedRectangle(cardRR, br, isFlashing ? 1.4f : 1.0f);
                } else if (isFlashing && !flashIsWait) {
                    br->SetColor(hex_col(APPLE_GREEN, 0.40f + 0.45f * pulse));
                    d2dRt_->DrawRoundedRectangle(cardRR, br, 1.4f);
                } else if (isUnread) {
                    br->SetColor(hex_col(APPLE_GREEN, isHover ? 0.60f : 0.42f));
                    d2dRt_->DrawRoundedRectangle(cardRR, br, 1.15f);
                } else if (isRunning) {
                    uint32_t runBorderHex = t.maybeStalled ? APPLE_ORANGE : APPLE_GREEN;
                    br->SetColor(hex_col(runBorderHex, isHover ? 0.42f : 0.24f));
                    d2dRt_->DrawRoundedRectangle(cardRR, br, 1.0f);
                } else if (isHover) {
                    br->SetColor(rgba(255, 255, 255, 0.16f));
                    d2dRt_->DrawRoundedRectangle(cardRR, br, 1.0f);
                }

                // Status dot
                uint32_t dotHex = isWaiting ? APPLE_ORANGE
                                : isRunning ? (t.maybeStalled ? APPLE_ORANGE : APPLE_GREEN)
                                : ((isFlashing || isUnread) ? APPLE_GREEN
                                : (t.status == TaskStatus::Idle ? APPLE_BLUE_BRIGHT : APPLE_GRAY));
                float line1MidY = (tier == UiTier::Mini) ? (cardRc.top + ch * 0.5f) : (cardRc.top + 20.5f * s);
                float rowDotX = cardRc.left + (tier == UiTier::Mini ? 12.0f : 15.0f) * s;
                if (isRunning || isWaiting || isFlashing) {
                    br->SetColor(hex_col(dotHex, 0.26f * pulse));
                    d2dRt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rowDotX, line1MidY), 7.0f * s, 7.0f * s), br);
                }
                br->SetColor(hex_col(dotHex, (isRunning || isFlashing) ? (0.75f + 0.25f * pulse) : 0.95f));
                d2dRt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rowDotX, line1MidY), 3.8f * s, 3.8f * s), br);

                bool isAgy = (t.kind == AgentKind::Antigravity);
                bool isClaude = (t.kind == AgentKind::Claude);
                auto drawBrandLogoAt = [&](float lx, float ly, float lsz) {
                    if (isAgy) draw_antigravity_logo(d2dRt_, lx, ly, lsz);
                    else if (isClaude) draw_claude_logo(d2dRt_, lx, ly, lsz);
                    else draw_codex_logo(d2dRt_, lx, ly, lsz);
                };

                // Adaptive Brand Mark:
                // - Mini & Compact: Crisp standalone 18px Official Logo squircle (gives +85px room to title!)
                // - Standard & Wide: Full Glass Capsule ([Official Logo] + Codex / Antigravity / Claude)
                float afterBrandX = cardRc.left + 26.0f * s;
                if (tier == UiTier::Mini || tier == UiTier::Compact) {
                    float logoSz = (tier == UiTier::Mini ? 18.0f : 19.0f) * s;
                    float lx = cardRc.left + (tier == UiTier::Mini ? 22.0f : 26.0f) * s;
                    float ly = line1MidY - logoSz * 0.5f;
                    drawBrandLogoAt(lx, ly, logoSz);
                    afterBrandX = lx + logoSz + 8.0f * s;
                } else {
                    const wchar_t* brandTxt = isAgy ? L"Antigravity" : (isClaude ? L"Claude" : L"Codex");
                    float logoSz = 16.5f * s;
                    float badgeH = 23.0f * s;
                    float badgeW = isAgy ? (98.0f * s) : (isClaude ? (72.0f * s) : (68.0f * s));
                    float badgeX = cardRc.left + 26.0f * s;
                    float badgeY = line1MidY - badgeH * 0.5f;

                    D2D1_RECT_F badgeRc = D2D1::RectF(badgeX, badgeY, badgeX + badgeW, badgeY + badgeH);
                    D2D1_ROUNDED_RECT badgeRR = D2D1::RoundedRect(badgeRc, badgeH * 0.5f, badgeH * 0.5f);
                    if (isAgy) {
                        br->SetColor(rgba(255, 255, 255, 0.085f));
                        d2dRt_->FillRoundedRectangle(badgeRR, br);
                        br->SetColor(rgba(255, 255, 255, 0.14f));
                    } else if (isClaude) {
                        br->SetColor(hex_col(0xD97757, 0.14f));
                        d2dRt_->FillRoundedRectangle(badgeRR, br);
                        br->SetColor(hex_col(0xE89274, 0.30f));
                    } else {
                        br->SetColor(hex_col(0x7A9DFF, 0.14f));
                        d2dRt_->FillRoundedRectangle(badgeRR, br);
                        br->SetColor(hex_col(0xB1A7FF, 0.28f));
                    }
                    d2dRt_->DrawRoundedRectangle(badgeRR, br, 0.85f);

                    float logoX = badgeX + 4.5f * s;
                    float logoY = badgeY + (badgeH - logoSz) * 0.5f;
                    drawBrandLogoAt(logoX, logoY, logoSz);

                    D2D1_RECT_F brandNameRc = D2D1::RectF(logoX + logoSz + 5.5f * s, badgeY, badgeRc.right - 6.0f * s, badgeRc.bottom);
                    br->SetColor(isAgy ? hex_col(APPLE_LABEL, 0.94f)
                               : (isClaude ? hex_col(0xFFEDD5, 0.98f) : hex_col(0xE0E7FF, 0.98f)));
                    if (tfBadge_) {
                        d2dRt_->DrawTextW(brandTxt, static_cast<UINT32>(wcslen(brandTxt)), tfBadge_, brandNameRc, br);
                    }
                    afterBrandX = badgeRc.right + 9.0f * s;
                }

                // Right-aligned Status + Run Duration / Elapsed + Jump Arrow
                std::wstring rightTxt;
                if (isWaiting) {
                    rightTxt = tr(zh, L"待确认", L"Waiting");
                } else if (isRunning) {
                    rightTxt = t.maybeStalled ? tr(zh, L"停滞", L"Stalled") : tr(zh, L"运行", L"Running");
                    if (tier != UiTier::Mini) {
                        int64_t runSec = (t.runStartEpochSec > 0) ? std::max<int64_t>(0, nowSec - t.runStartEpochSec) : 0;
                        if (runSec >= 1) rightTxt += L" " + format_duration_i18n(runSec);
                    }
                } else if (isFlashing && !flashIsWait) {
                    rightTxt = tr(zh, L"刚完成", L"Done!");
                    if (tier != UiTier::Mini && t.lastRunDurationSec >= 5) {
                        rightTxt += L" " + format_duration_i18n(t.lastRunDurationSec);
                    }
                } else if (isUnread) {
                    rightTxt = tr(zh, L"待查看", L"Unread");
                    if (tier != UiTier::Mini) {
                        if (t.lastRunDurationSec >= 5 && t.updatedEpochSec > 0 && (nowSec - t.updatedEpochSec) < 300) {
                            rightTxt += L" " + format_duration_i18n(t.lastRunDurationSec);
                        } else {
                            std::wstring rel = format_relative_time_i18n(t.updatedEpochSec, nowSec, zh);
                            if (!rel.empty()) rightTxt += L" " + rel;
                        }
                    }
                } else {
                    rightTxt = (t.status == TaskStatus::Idle ? tr(zh, L"空闲", L"Idle") : tr(zh, L"已完成", L"Done"));
                    if (tier != UiTier::Mini) {
                        if (t.lastRunDurationSec >= 5 && t.updatedEpochSec > 0 && (nowSec - t.updatedEpochSec) < 300) {
                            rightTxt += L" " + format_duration_i18n(t.lastRunDurationSec);
                        } else {
                            std::wstring rel = format_relative_time_i18n(t.updatedEpochSec, nowSec, zh);
                            if (!rel.empty()) rightTxt += L" " + rel;
                        }
                    }
                }

                bool hasTarget = (t.targetHwnd != nullptr);
                float arrowSpace = hasTarget ? 16.0f * s : 0.0f;
                float statusW = (tier == UiTier::Mini ? (zh ? 52.0f : 62.0f) : 118.0f) * s;
                D2D1_RECT_F statusRc = D2D1::RectF(cardRc.right - 10.0f * s - arrowSpace - statusW,
                                                   line1MidY - 11.0f * s,
                                                   cardRc.right - 10.0f * s - arrowSpace,
                                                   line1MidY + 11.0f * s);
                br->SetColor(hex_col(dotHex, 0.96f));
                if (tfStatus_) {
                    d2dRt_->DrawTextW(rightTxt.c_str(), static_cast<UINT32>(rightTxt.size()), tfStatus_, statusRc, br);
                }
                if (hasTarget) {
                    draw_arrow_icon(d2dRt_, cardRc.right - 15.0f * s, line1MidY, 8.2f * s,
                                    isHover ? hex_col(APPLE_LABEL, 0.96f) : hex_col(dotHex, 0.85f));
                }

                // Line 1 Title: Task Rename / Summary
                std::wstring titleStr = !t.summary.empty() ? t.summary : t.projectName;
                if (t.sourceLabel == L"VSC" && tier != UiTier::Mini) titleStr += L" · VS Code";
                if (is_task_muted(t.id) && tier != UiTier::Mini) {
                    titleStr += tr(zh, L" · 静音", L" · Muted");
                }
                D2D1_RECT_F projRc = D2D1::RectF(afterBrandX, line1MidY - 12.0f * s,
                                                 statusRc.left - 6.0f * s, line1MidY + 12.0f * s);
                br->SetColor(hex_col(APPLE_LABEL, 0.96f));
                if (tfTitle_) {
                    d2dRt_->DrawTextW(titleStr.c_str(), static_cast<UINT32>(titleStr.size()), tfTitle_, projRc, br);
                }

                // Line 2 (Compact / Standard / Wide — omitted completely in Mini 1-line mode!)
                if (tier != UiTier::Mini) {
                    float line2Top = (tier == UiTier::Compact ? 32.5f : 36.5f) * s;
                    float line2Bot = line2Top + 21.0f * s;

                    std::wstring leftMeta;
                    if (!t.model.empty()) leftMeta = t.model;
                    if (tier != UiTier::Compact && !t.projectName.empty()) {
                        if (!leftMeta.empty()) leftMeta += L" · ";
                        leftMeta += t.projectName;
                    }
                    // Disambiguate multiple visible tasks sharing the same workspacePath
                    if (!t.workspacePath.empty()) {
                        auto wcIt = wsCount.find(t.workspacePath);
                        if (wcIt != wsCount.end() && wcIt->second > 1) {
                            std::wstring disambig;
                            if (!t.gitBranch.empty()) {
                                auto bcIt = wsBranchCount.find(t.workspacePath + L"|" + t.gitBranch);
                                if (bcIt != wsBranchCount.end() && bcIt->second == 1) {
                                    disambig = t.gitBranch;
                                } else if (t.cliPid != 0) {
                                    disambig = t.gitBranch + L" #" + std::to_wstring(t.cliPid);
                                } else {
                                    disambig = t.gitBranch;
                                }
                            } else if (t.cliPid != 0) {
                                disambig = L"#" + std::to_wstring(t.cliPid);
                            }
                            if (!disambig.empty()) {
                                if (!leftMeta.empty()) leftMeta += L" · ";
                                leftMeta += disambig;
                            }
                        }
                    }
                    // In Wide tier, also enrich with terminal hint & compact token/context stats if available
                    if (tier == UiTier::Wide && !t.windowHint.empty()) {
                        if (!leftMeta.empty()) leftMeta += L" · ";
                        leftMeta += t.windowHint;
                    }
                    if (tier == UiTier::Wide) {
                        if (t.totalTokens > 0) {
                            if (!leftMeta.empty()) leftMeta += L" · ";
                            leftMeta += format_tokens_compact(t.totalTokens) + L" tok";
                        }
                        if (t.contextUsedPct >= 0) {
                            if (!leftMeta.empty()) leftMeta += L" · ";
                            leftMeta += std::to_wstring(std::clamp(t.contextUsedPct, 0, 100)) + L"% ctx";
                        }
                    }

                    float progW = 0.0f;
                    if (!t.detail.empty()) {
                        float maxProgW = (cardRc.right - cardRc.left) * 0.48f;
                        progW = std::min(maxProgW, std::max(72.0f * s, (static_cast<float>(t.detail.size()) * 9.0f + 12.0f) * s));
                        D2D1_RECT_F progRc = D2D1::RectF(cardRc.right - 14.0f * s - progW, cardRc.top + line2Top,
                                                         cardRc.right - 14.0f * s, cardRc.top + line2Bot);
                        br->SetColor((isRunning || isWaiting) ? hex_col(dotHex, 0.92f) : hex_col(APPLE_SECONDARY, 0.68f));
                        if (tfSubRight_) {
                            d2dRt_->DrawTextW(t.detail.c_str(), static_cast<UINT32>(t.detail.size()), tfSubRight_, progRc, br);
                        }
                    }

                    D2D1_RECT_F subRc = D2D1::RectF(cardRc.left + 26.0f * s, cardRc.top + line2Top,
                                                    cardRc.right - 14.0f * s - (progW > 0.0f ? (progW + 8.0f * s) : 0.0f),
                                                    cardRc.top + line2Bot);
                    br->SetColor(hex_col(APPLE_SECONDARY, 0.72f));
                    if (tfSub_) {
                        d2dRt_->DrawTextW(leftMeta.c_str(), static_cast<UINT32>(leftMeta.size()), tfSub_, subRc, br);
                    }
                }

                // Subtle thin context usage bar in Wide mode (omitted when unavailable)
                if (tier == UiTier::Wide && t.contextUsedPct >= 0) {
                    int pct = std::clamp(t.contextUsedPct, 0, 100);
                    float barX = cardRc.left + 26.0f * s;
                    float barW = std::max(40.0f * s, (cardRc.right - 14.0f * s) - barX);
                    float barH = 2.6f * s;
                    float barY = cardRc.bottom - 5.5f * s;
                    D2D1_RECT_F trackRc = D2D1::RectF(barX, barY, barX + barW, barY + barH);
                    br->SetColor(rgba(255, 255, 255, 0.08f));
                    d2dRt_->FillRoundedRectangle(D2D1::RoundedRect(trackRc, barH * 0.5f, barH * 0.5f), br);
                    float fillW = barW * (static_cast<float>(pct) / 100.0f);
                    if (fillW > 1.0f) {
                        uint32_t barCol = (pct >= 90) ? 0xFF453A : (pct >= 70 ? APPLE_ORANGE : APPLE_GREEN);
                        D2D1_RECT_F fillRc = D2D1::RectF(barX, barY, barX + fillW, barY + barH);
                        br->SetColor(hex_col(barCol, 0.65f));
                        d2dRt_->FillRoundedRectangle(D2D1::RoundedRect(fillRc, barH * 0.5f, barH * 0.5f), br);
                    }
                }

                // Line 3 (Wide Pro Tier ONLY): Inline Live Subagent Mini-Pills Strip!
                if (tier == UiTier::Wide && !t.subagents.empty()) {
                    float px = cardRc.left + 26.0f * s;
                    float py = cardRc.top + 62.5f * s;
                    float ph = 20.0f * s;
                    float maxRight = cardRc.right - 14.0f * s;

                    for (size_t si = 0; si < t.subagents.size(); ++si) {
                        const auto& sa = t.subagents[si];
                        std::wstring label = (sa.waiting ? L"◉ " : (sa.running ? L"● " : L"○ ")) + sa.name;
                        float pw = std::max(58.0f * s, (static_cast<float>(label.size()) * 7.6f + 16.0f) * s);
                        if (px + pw > maxRight) {
                            int rem = static_cast<int>(t.subagents.size() - si);
                            std::wstring more = L"+" + std::to_wstring(rem);
                            float mw = 34.0f * s;
                            if (px + mw <= maxRight) {
                                D2D1_RECT_F mr = D2D1::RectF(px, py, px + mw, py + ph);
                                br->SetColor(rgba(255, 255, 255, 0.06f));
                                d2dRt_->FillRoundedRectangle(D2D1::RoundedRect(mr, ph * 0.5f, ph * 0.5f), br);
                                br->SetColor(hex_col(APPLE_SECONDARY, 0.65f));
                                if (tfHeaderPill_) d2dRt_->DrawTextW(more.c_str(), static_cast<UINT32>(more.size()), tfHeaderPill_, mr, br);
                            }
                            break;
                        }
                        D2D1_RECT_F pr = D2D1::RectF(px, py, px + pw, py + ph);
                        D2D1_ROUNDED_RECT prr = D2D1::RoundedRect(pr, ph * 0.5f, ph * 0.5f);
                        uint32_t scCol = sa.waiting ? APPLE_ORANGE : (sa.running ? APPLE_GREEN : APPLE_SECONDARY);
                        br->SetColor(hex_col(scCol, (sa.running || sa.waiting) ? 0.16f : 0.06f));
                        d2dRt_->FillRoundedRectangle(prr, br);
                        br->SetColor(hex_col(scCol, (sa.running || sa.waiting) ? 0.95f : 0.65f));
                        if (tfHeaderPill_) {
                            d2dRt_->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), tfHeaderPill_, pr, br);
                        }
                        px += pw + 6.0f * s;
                    }
                }
            }

            if (static_cast<int>(snapshot_.tasks.size()) > MAX_VISIBLE_TASKS) {
                int extra = static_cast<int>(snapshot_.tasks.size()) - MAX_VISIBLE_TASKS;
                std::wstring foot = zh ? (L"+ 还有 " + std::to_wstring(extra) + L" 个较早任务")
                                       : (L"+ " + std::to_wstring(extra) + L" more sessions");
                float footY = cardTops_.empty() ? static_cast<float>(cardTopOffset_)
                            : static_cast<float>(cardTops_.back() + cardHeights_.back() + cardGap_);
                D2D1_RECT_F footRc = D2D1::RectF(12.0f * s, footY, static_cast<float>(w) - 12.0f * s, footY + 22.0f * s);
                br->SetColor(hex_col(APPLE_SECONDARY, 0.50f));
                if (tfCenter_) d2dRt_->DrawTextW(foot.c_str(), static_cast<UINT32>(foot.size()), tfCenter_, footRc, br);
            }
        }
    }

    // Subtle Apple-style diagonal resize grip in bottom-right corner
    if (!cfg_.collapsed) {
        bool gripHot = ((hoverEdge_ & (EDGE_RIGHT | EDGE_BOTTOM)) == (EDGE_RIGHT | EDGE_BOTTOM)) || resizing_;
        br->SetColor(rgba(255, 255, 255, gripHot ? 0.48f : 0.16f));
        float gx = static_cast<float>(w) - 6.0f * s;
        float gy = static_cast<float>(h) - 6.0f * s;
        d2dRt_->DrawLine(D2D1::Point2F(gx - 6.0f * s, gy), D2D1::Point2F(gx, gy - 6.0f * s), br, 1.15f);
        d2dRt_->DrawLine(D2D1::Point2F(gx - 2.5f * s, gy), D2D1::Point2F(gx, gy - 2.5f * s), br, 1.15f);
    }

    br->Release();
    HRESULT hr = d2dRt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        release_d2d();
        init_d2d();
    }
}

void HudWindow::update_layout_and_render() {
    if (!hwnd_ || !visible_) return;

    compute_layout();
    ensure_dib(width_, height_);
    if (!memDc_ || !dibBits_) return;

    ZeroMemory(dibBits_, static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4);
    render_to_dc(memDc_, width_, height_);

    POINT ptSrc{0, 0};
    SIZE szWnd{width_, height_};
    RECT curRect{};
    GetWindowRect(hwnd_, &curRect);
    POINT ptDst{curRect.left, curRect.top};

    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    HDC scr = GetDC(nullptr);
    UpdateLayeredWindow(hwnd_, scr, &ptDst, &szWnd, memDc_, &ptSrc, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, scr);
    if (!toasts_.empty() || (toastHwnd_ && IsWindowVisible(toastHwnd_))) {
        render_toasts();
    }
}

bool HudWindow::render_preview_png(const std::wstring& outPngPath, int overrideLogicalWidth,
                                   bool useDemoData, int langOverride) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HudWindow temp;
    temp.load_config();
    if (langOverride >= 0 && langOverride <= 2) temp.cfg_.langMode = langOverride;
    const bool zh = resolve_is_chinese(temp.cfg_.langMode);
    temp.cfg_.clickThrough = false;
    temp.cfg_.alwaysOnTop = true;
    temp.cfg_.collapsed = false;
    if (overrideLogicalWidth > 0) {
        temp.cfg_.customWidth = std::clamp(overrideLogicalWidth, 220, 920);
        temp.cfg_.fontScalePct = 100;
    }
    temp.dpiScale_ = 1.0f;
    if (!temp.init_d2d()) {
        CoUninitialize();
        return false;
    }
    if (useDemoData) {
        int64_t now = now_epoch_sec();
        PollSnapshot demo;
        demo.polledAt = now;
        demo.waitingCount = 1;
        demo.runningCount = 2;
        demo.idleCount = 1;

        AgentTask t1;
        t1.kind = AgentKind::Codex;
        t1.status = TaskStatus::Waiting;
        t1.id = L"demo-1";
        t1.summary = L"Refactor OAuth2 token refresh flow";
        t1.projectName = L"acme-gateway";
        t1.model = L"GPT-6.3 Astra High";
        t1.detail = tr(zh, L"等待审批 · 子代理 2/4", L"Approval needed · Sub 2/4");
        t1.windowHint = L"Terminal";
        t1.updatedEpochSec = now - 8;
        t1.targetHwnd = reinterpret_cast<HWND>(1);
        t1.subagentCount = 2;
        t1.totalSubagents = 4;
        t1.subagents = {
            {L"auth_core", true, false, now - 4},
            {L"unit_tests", true, false, now - 6},
            {L"security_audit", false, false, now - 50},
            {L"docs_sync", false, false, now - 90}
        };

        AgentTask t2;
        t2.kind = AgentKind::Antigravity;
        t2.status = TaskStatus::Running;
        t2.id = L"demo-2";
        t2.summary = L"Build responsive glass HUD layout";
        t2.projectName = L"agent-pulse";
        t2.model = L"Gemini Neon High";
        t2.detail = tr(zh, L"Step 42 · 调用工具", L"Step 42 · Running tool");
        t2.windowHint = L"Terminal";
        t2.runStartEpochSec = now - 135;
        t2.updatedEpochSec = now - 2;
        t2.targetHwnd = reinterpret_cast<HWND>(1);

        AgentTask t3;
        t3.kind = AgentKind::Claude;
        t3.status = TaskStatus::Running;
        t3.id = L"demo-3";
        t3.summary = L"Optimize WebSocket reconnect backoff";
        t3.projectName = L"realtime-sdk";
        t3.model = L"Claude Sonnet 4.6";
        t3.detail = tr(zh, L"思考中 · 子代理 1/2", L"Thinking · Sub 1/2");
        t3.windowHint = L"Terminal";
        t3.runStartEpochSec = now - 48;
        t3.updatedEpochSec = now - 3;
        t3.targetHwnd = reinterpret_cast<HWND>(1);
        t3.subagentCount = 1;
        t3.totalSubagents = 2;
        t3.subagents = {
            {L"ws_bench", true, false, now - 5},
            {L"trace_check", false, false, now - 40}
        };

        AgentTask t4;
        t4.kind = AgentKind::Antigravity;
        t4.status = TaskStatus::Idle;
        t4.id = L"demo-4";
        t4.summary = L"API schema migration review";
        t4.projectName = L"cloud-console";
        t4.model = L"Gemini Helium Medium";
        t4.detail = tr(zh, L"Step 128 · 空闲", L"Step 128 · Idle");
        t4.windowHint = L"Terminal";
        t4.updatedEpochSec = now - 420;
        t4.targetHwnd = reinterpret_cast<HWND>(1);

        demo.tasks = {t1, t2, t3, t4};
        temp.snapshot_ = std::move(demo);
        temp.selfCpuPct_ = 0.1;
        temp.selfRamMb_ = 13.8;
    } else {
        AgentTracker tracker;
        temp.snapshot_ = tracker.poll(temp.cfg_);
        temp.sample_sys_metrics();
        Sleep(80);
        temp.sample_sys_metrics();
    }
    temp.hoverRow_ = -1;
    temp.compute_layout();
    // Render onto temp DIB directly (exact window size)
    temp.ensure_dib(temp.width_, temp.height_);
    if (!temp.memDc_ || !temp.dibBits_) {
        CoUninitialize();
        return false;
    }
    ZeroMemory(temp.dibBits_, static_cast<size_t>(temp.width_) * static_cast<size_t>(temp.height_) * 4);
    temp.render_to_dc(temp.memDc_, temp.width_, temp.height_);

    // Encode premultiplied BGRA DIB to PNG via WIC
    bool ok = false;
    IWICImagingFactory* wic = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&wic))) && wic) {
        IWICStream* stream = nullptr;
        IWICBitmapEncoder* enc = nullptr;
        IWICBitmapFrameEncode* frame = nullptr;
        if (SUCCEEDED(wic->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromFilename(outPngPath.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
            SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) &&
            SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) &&
            SUCCEEDED(frame->Initialize(nullptr)) &&
            SUCCEEDED(frame->SetSize(static_cast<UINT>(temp.width_), static_cast<UINT>(temp.height_)))) {
            WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppPBGRA;
            frame->SetPixelFormat(&fmt);
            UINT stride = static_cast<UINT>(temp.width_ * 4);
            UINT bufSz = stride * static_cast<UINT>(temp.height_);
            if (SUCCEEDED(frame->WritePixels(static_cast<UINT>(temp.height_), stride, bufSz,
                                             static_cast<BYTE*>(temp.dibBits_))) &&
                SUCCEEDED(frame->Commit()) &&
                SUCCEEDED(enc->Commit())) {
                ok = true;
            }
        }
        safe_release(frame);
        safe_release(enc);
        safe_release(stream);
        wic->Release();
    }
    CoUninitialize();
    return ok;
}

int HudWindow::hit_test_resize_edge(int x, int y) const {
    // Allow slightly wider grab zone on corners so edge resizing feels effortless
    int edgePad = std::max(6, static_cast<int>(std::lround(7.0f * dpiScale_)));
    int cornerPad = std::max(12, static_cast<int>(std::lround(14.0f * dpiScale_)));

    bool nearL = (x <= edgePad);
    bool nearR = (x >= width_ - edgePad);
    bool nearT = (y <= edgePad);
    bool nearB = (y >= height_ - edgePad);

    // Corner boost
    if (x <= cornerPad && y <= cornerPad) { nearL = true; nearT = true; }
    if (x >= width_ - cornerPad && y <= cornerPad) { nearR = true; nearT = true; }
    if (x <= cornerPad && y >= height_ - cornerPad) { nearL = true; nearB = true; }
    if (x >= width_ - cornerPad && y >= height_ - cornerPad) { nearR = true; nearB = true; }

    // Never steal clicks from the 4 circular header buttons unless strictly on outer 4px rim
    if (hit_test_header_btn(x, y) != 0) {
        if (x > 4 && x < width_ - 4 && y > 4 && y < height_ - 4) return 0;
    }

    int mask = 0;
    if (nearL) mask |= EDGE_LEFT;
    if (nearR) mask |= EDGE_RIGHT;
    if (nearT) mask |= EDGE_TOP;
    if (nearB) mask |= EDGE_BOTTOM;
    return mask;
}

void HudWindow::set_cursor_for_edge(int edge) const {
    LPWSTR curId = IDC_ARROW;
    if (edge == (EDGE_LEFT | EDGE_TOP) || edge == (EDGE_RIGHT | EDGE_BOTTOM)) curId = IDC_SIZENWSE;
    else if (edge == (EDGE_RIGHT | EDGE_TOP) || edge == (EDGE_LEFT | EDGE_BOTTOM)) curId = IDC_SIZENESW;
    else if (edge & (EDGE_LEFT | EDGE_RIGHT)) curId = IDC_SIZEWE;
    else if (edge & (EDGE_TOP | EDGE_BOTTOM)) curId = IDC_SIZENS;
    SetCursor(LoadCursorW(nullptr, curId));
}

int HudWindow::hit_test_header_btn(int x, int y) const {
    if (pt_in_rect(btnPin_, x, y)) return 1;
    if (pt_in_rect(btnClickThrough_, x, y)) return 2;
    if (pt_in_rect(btnCollapse_, x, y)) return 3;
    if (pt_in_rect(btnHide_, x, y)) return 4;
    return 0;
}

int HudWindow::hit_test_row(int x, int y) const {
    if (cfg_.collapsed || visibleTaskCount_ <= 0) return -1;
    if (x < 6 || x > width_ - 6) return -1;
    for (int i = 0; i < visibleTaskCount_ && i < static_cast<int>(cardTops_.size()); ++i) {
        int top = cardTops_[static_cast<size_t>(i)];
        int bot = top + cardHeights_[static_cast<size_t>(i)];
        if (y >= top && y <= bot) return i;
    }
    return -1;
}

void HudWindow::on_row_clicked(int rowIdx) {
    if (rowIdx < 0 || rowIdx >= static_cast<int>(snapshot_.tasks.size())) return;
    hide_tooltip();
    const auto& task = snapshot_.tasks[static_cast<size_t>(rowIdx)];
    bool clearedUnread = (unreadDone_.erase(task.id) > 0);
    dismiss_toast_for_task(task.id);
    if (clearedUnread) {
        update_layout_and_render();
    }
    HWND target = task.targetHwnd;

    if (target && IsWindow(target)) {
        ProcessScanner::restore_and_focus_task(target, task.kind, task.projectName, task.summary);
        return;
    }

    ProcessScanner ps;
    ps.scan();
    if (task.cliPid != 0) {
        for (const auto& lp : ps.cli_processes()) {
            if (lp.pid == task.cliPid && lp.terminalHwnd) {
                ProcessScanner::restore_and_focus_task(lp.terminalHwnd, task.kind, task.projectName, task.summary);
                return;
            }
        }
    }
    if (task.sourceLabel == L"VSC") {
        HWND h = ps.find_vscode_window(task.projectName);
        if (h) { ProcessScanner::restore_and_focus(h); return; }
    }
    HWND h = ps.find_terminal_by_title(task.projectName);
    if (h) ProcessScanner::restore_and_focus_task(h, task.kind, task.projectName, task.summary);
}

LRESULT CALLBACK HudWindow::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    HudWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<HudWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<HudWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->handle_message(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void HudWindow::sample_sys_metrics() {
    HANDLE self = GetCurrentProcess();

    // AgentPulse own Private Memory (MB)
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(self, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        selfRamMb_ = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
    }

    // AgentPulse own CPU % (normalized across logical cores, matching Task Manager)
    if (cpuCoreCount_ <= 1) {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        cpuCoreCount_ = std::max<DWORD>(1, si.dwNumberOfProcessors);
    }

    FILETIME ftCreate{}, ftExit{}, ftKernel{}, ftUser{}, ftNow{};
    GetSystemTimeAsFileTime(&ftNow);
    if (GetProcessTimes(self, &ftCreate, &ftExit, &ftKernel, &ftUser)) {
        auto toU64 = [](const FILETIME& ft) -> ULONGLONG {
            return (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
        };
        ULONGLONG procTime = toU64(ftKernel) + toU64(ftUser);
        ULONGLONG wallTime = toU64(ftNow);
        if (hasCpuSample_ && wallTime > prevWallTime_) {
            ULONGLONG dProc = (procTime >= prevProcCpuTime_) ? (procTime - prevProcCpuTime_) : 0;
            ULONGLONG dWall = wallTime - prevWallTime_;
            double pct = (static_cast<double>(dProc) / (static_cast<double>(dWall) * static_cast<double>(cpuCoreCount_))) * 100.0;
            selfCpuPct_ = std::clamp(pct, 0.0, 100.0);
        }
        prevProcCpuTime_ = procTime;
        prevWallTime_ = wallTime;
        hasCpuSample_ = true;
    }
}

void HudWindow::process_state_transitions(const PollSnapshot& next) {
    ULONGLONG nowMs = GetTickCount64();
    const bool zh = resolve_is_chinese(cfg_.langMode);

    HWND fgHwnd = GetForegroundWindow();
    std::unordered_map<HWND, int> tasksPerHwnd;
    for (const auto& t : next.tasks) {
        if (t.targetHwnd) tasksPerHwnd[t.targetHwnd]++;
    }
    auto isUserViewingTask = [&](const AgentTask& t) -> bool {
        if (!t.targetHwnd || t.targetHwnd != fgHwnd) return false;
        wchar_t cls[64]{};
        GetClassNameW(t.targetHwnd, cls, 64);
        bool isWt = (wcscmp(cls, L"CASCADIA_HOSTING_WINDOW_CLASS") == 0);
        // Standalone CMD/PowerShell/VS Code -> always unambiguous.
        // Windows Terminal -> only unambiguous if a single live task lives in that WT window.
        if (!isWt) return true;
        auto hit = tasksPerHwnd.find(t.targetHwnd);
        return (hit != tasksPerHwnd.end() && hit->second <= 1);
    };

    if (hasInitializedStates_) {
        bool chimeDone = false;
        bool chimeWait = false;
        for (const auto& t : next.tasks) {
            bool muted = is_task_muted(t.id);
            auto pit = prevTaskStatus_.find(t.id);
            if (pit != prevTaskStatus_.end()) {
                TaskStatus prev = pit->second;
                std::wstring title = !t.summary.empty() ? t.summary : t.projectName;
                title = truncate_text(title, 48);

                if (prev == TaskStatus::Running &&
                    (t.status == TaskStatus::Idle || t.status == TaskStatus::RecentDone)) {
                    flashAlerts_[t.id] = {nowMs + 7000ULL, false};
                    if (!isUserViewingTask(t)) {
                        unreadDone_.insert(t.id);
                    }
                    if (!muted) {
                        chimeDone = true;
                        if (cfg_.nativeNotify) {
                            std::wstring body = tr(zh, L"任务已完成", L"Task finished");
                            if (t.lastRunDurationSec >= 5) {
                                body += L" (" + format_duration_i18n(t.lastRunDurationSec) + L")";
                            }
                            push_toast(t, body, APPLE_GREEN, 0);
                        }
                    }
                } else if (prev != TaskStatus::Waiting && t.status == TaskStatus::Waiting) {
                    flashAlerts_[t.id] = {nowMs + 8000ULL, true};
                    if (!muted) {
                        chimeWait = true;
                        if (cfg_.nativeNotify) {
                            push_toast(t,
                                       tr(zh, L"需要你的确认或输入", L"Needs your approval or input"),
                                       APPLE_ORANGE, 1);
                        }
                    }
                }
            }

            // Fire stalled bubble once on rising edge (never spam repeated alerts)
            bool prevStalled = false;
            auto sit = prevTaskStalled_.find(t.id);
            if (sit != prevTaskStalled_.end()) prevStalled = sit->second;
            if (!prevStalled && t.maybeStalled && t.status == TaskStatus::Running && !muted && cfg_.nativeNotify) {
                push_toast(t,
                           tr(zh, L"运行中长时间无新输出，建议点开检查",
                                  L"Running with no new output for a while"),
                           APPLE_ORANGE, 2);
            }
        }
        if (cfg_.soundAlert) {
            if (chimeWait) MessageBeep(MB_ICONEXCLAMATION);
            else if (chimeDone) MessageBeep(MB_OK);
        }
    }
    hasInitializedStates_ = true;

    prevTaskStatus_.clear();
    prevTaskStalled_.clear();
    std::unordered_map<std::wstring, const AgentTask*> activeMap;
    for (const auto& t : next.tasks) {
        prevTaskStatus_[t.id] = t.status;
        prevTaskStalled_[t.id] = t.maybeStalled;
        activeMap[t.id] = &t;
        bool viewing = isUserViewingTask(t);
        // Clear unread badge when task starts a new active turn or user focuses its window
        if (t.status == TaskStatus::Running || t.status == TaskStatus::Waiting || viewing) {
            unreadDone_.erase(t.id);
        }
        if (viewing) {
            dismiss_toast_for_task(t.id);
        }
    }
    for (auto it = unreadDone_.begin(); it != unreadDone_.end(); ) {
        if (activeMap.find(*it) == activeMap.end()) it = unreadDone_.erase(it);
        else ++it;
    }
    // Clear persistent bubbles when their corresponding task closes or its state changes
    for (auto it = toasts_.begin(); it != toasts_.end(); ) {
        auto ait = activeMap.find(it->taskId);
        if (ait == activeMap.end()) {
            it = toasts_.erase(it);
            continue;
        }
        const AgentTask* t = ait->second;
        bool clearIt = false;
        if (it->reason == 0 && (t->status == TaskStatus::Running || t->status == TaskStatus::Waiting)) {
            clearIt = true; // Done bubble cleared when next turn begins
        } else if (it->reason == 1 && t->status != TaskStatus::Waiting) {
            clearIt = true; // Waiting bubble cleared when user responds
        } else if (it->reason == 2 && !(t->status == TaskStatus::Running && t->maybeStalled)) {
            clearIt = true; // Stalled bubble cleared when output resumes or task finishes
        }
        if (clearIt) it = toasts_.erase(it);
        else ++it;
    }

    // Expire finished flashes and count active "just finished" badges
    justFinishedCount_ = 0;
    for (auto it = flashAlerts_.begin(); it != flashAlerts_.end(); ) {
        if (it->second.untilMs <= nowMs) {
            it = flashAlerts_.erase(it);
        } else {
            if (!it->second.isWaiting) ++justFinishedCount_;
            ++it;
        }
    }
}

void HudWindow::clamp_window_to_monitor() {
    if (!hwnd_) return;
    compute_layout();

    RECT curRect{};
    GetWindowRect(hwnd_, &curRect);
    int winX = (cfg_.posX != -99999) ? cfg_.posX : curRect.left;
    int winY = (cfg_.posY != -99999) ? cfg_.posY : curRect.top;
    RECT targetRc{winX, winY, winX + width_, winY + height_};

    HMONITOR mon = MonitorFromRect(&targetRc, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return;

    const RECT& wa = mi.rcWork;
    int nx = winX;
    int ny = winY;
    // Clamp fully back inside the nearest valid monitor work area if offscreen
    if (nx + width_ > wa.right) nx = wa.right - width_;
    if (ny + height_ > wa.bottom) ny = wa.bottom - height_;
    if (nx < wa.left) nx = wa.left;
    if (ny < wa.top) ny = wa.top;

    if (nx != curRect.left || ny != curRect.top || (cfg_.posX != nx || cfg_.posY != ny)) {
        cfg_.posX = nx;
        cfg_.posY = ny;
        HWND zAfter = cfg_.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST;
        SetWindowPos(hwnd_, zAfter, nx, ny, width_, height_, SWP_NOACTIVATE);
    }
}

void HudWindow::apply_filters(PollSnapshot& snap) const {
    std::vector<AgentTask> filtered;
    filtered.reserve(snap.tasks.size());
    int waiting = 0, running = 0, idle = 0;

    for (auto& t : snap.tasks) {
        if (t.kind == AgentKind::Codex && !cfg_.showCodex) continue;
        if (t.kind == AgentKind::Antigravity && !cfg_.showAntigravity) continue;
        if (t.kind == AgentKind::Claude && !cfg_.showClaude) continue;
        if (cfg_.activeOnly && t.status != TaskStatus::Waiting && t.status != TaskStatus::Running) continue;

        if (t.status == TaskStatus::Waiting) ++waiting;
        else if (t.status == TaskStatus::Running) ++running;
        else ++idle;

        filtered.push_back(std::move(t));
    }

    snap.tasks = std::move(filtered);
    snap.waitingCount = waiting;
    snap.runningCount = running;
    snap.idleCount = idle;
}

bool HudWindow::is_task_muted(const std::wstring& taskId) const {
    return mutedTasks_.find(taskId) != mutedTasks_.end();
}

void HudWindow::toggle_task_mute(const std::wstring& taskId) {
    if (taskId.empty()) return;
    if (mutedTasks_.find(taskId) != mutedTasks_.end()) {
        mutedTasks_.erase(taskId);
    } else {
        mutedTasks_.insert(taskId);
    }
    save_config();
    update_layout_and_render();
}

void HudWindow::start_update_check() {
    if (updateCheckInFlight_.exchange(true)) return;
    HWND targetHwnd = hwnd_;
    std::thread([this, targetHwnd]() {
        UpdateCheckResult res = check_latest_release(APP_VERSION);
        {
            std::lock_guard<std::mutex> lk(updateMutex_);
            pendingUpdateResult_ = std::move(res);
        }
        if (targetHwnd && IsWindow(targetHwnd)) {
            PostMessageW(targetHwnd, WM_APP_UPDATE_RESULT, 0, 0);
        } else {
            updateCheckInFlight_.store(false);
        }
    }).detach();
}

void HudWindow::handle_update_check_result() {
    updateCheckInFlight_.store(false);
    UpdateCheckResult res;
    {
        std::lock_guard<std::mutex> lk(updateMutex_);
        res = std::move(pendingUpdateResult_);
    }

    const bool zh = resolve_is_chinese(cfg_.langMode);
    if (!res.ok) {
        std::wstring msg = tr(zh, L"检查更新失败：", L"Update check failed: ") + res.errorMsg;
        show_tray_balloon(L"AgentPulse", msg, NIIF_WARNING | NIIF_NOSOUND);
        return;
    }

    if (!res.hasUpdate) {
        std::wstring msg = zh
            ? (L"当前已是最新版本 (v" + res.currentVersion + L")")
            : (L"You are up to date (v" + res.currentVersion + L")");
        show_tray_balloon(L"AgentPulse", msg, NIIF_INFO | NIIF_NOSOUND);
        return;
    }

    std::wstring prompt = zh
        ? (L"发现新版本 v" + res.latestVersion + L"（当前 v" + res.currentVersion + L"）。\n是否打开 GitHub 发布页面？")
        : (L"New version v" + res.latestVersion + L" is available (current v" + res.currentVersion + L").\nOpen the GitHub release page?");
    show_tray_balloon(L"AgentPulse",
                      zh ? (L"发现新版本 v" + res.latestVersion) : (L"Update available: v" + res.latestVersion),
                      NIIF_INFO | NIIF_NOSOUND);

    if (res.releaseUrl.rfind(L"https://github.com/", 0) == 0) {
        int ans = MessageBoxW(hwnd_, prompt.c_str(),
                              tr(zh, L"AgentPulse 检查更新", L"AgentPulse Update Check"),
                              MB_YESNO | MB_ICONINFORMATION | MB_SETFOREGROUND);
        if (ans == IDYES) {
            ShellExecuteW(nullptr, L"open", res.releaseUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    }
}

void HudWindow::apply_custom_order(PollSnapshot& snap) {
    // Seamlessly carry over a dragged slot if a newly-opened PID placeholder (e.g. cdx-pid-123)
    // later resolves into its real session thread ID on the same live PID.
    bool orderMutated = false;
    for (const auto& t : snap.tasks) {
        if (t.cliPid != 0) {
            auto pit = pidLastTaskId_.find(t.cliPid);
            if (pit != pidLastTaskId_.end() && pit->second != t.id) {
                for (auto& oid : customOrder_) {
                    if (oid == pit->second) {
                        oid = t.id;
                        orderMutated = true;
                        break;
                    }
                }
            }
            pidLastTaskId_[t.cliPid] = t.id;
        }
    }
    if (orderMutated) save_config();

    if (customOrder_.empty()) return;

    std::unordered_map<std::wstring, size_t> rankMap;
    rankMap.reserve(customOrder_.size());
    for (size_t i = 0; i < customOrder_.size(); ++i) {
        rankMap.emplace(customOrder_[i], i);
    }

    std::stable_sort(snap.tasks.begin(), snap.tasks.end(), [&](const AgentTask& a, const AgentTask& b) {
        bool aRecent = (a.status == TaskStatus::RecentDone);
        bool bRecent = (b.status == TaskStatus::RecentDone);
        if (aRecent != bRecent) return !aRecent;

        auto ia = rankMap.find(a.id);
        auto ib = rankMap.find(b.id);
        size_t ra = (ia != rankMap.end()) ? ia->second : SIZE_MAX;
        size_t rb = (ib != rankMap.end()) ? ib->second : SIZE_MAX;
        if (ra != rb) return ra < rb;

        if (a.launchTime != b.launchTime) return a.launchTime < b.launchTime;
        return a.id < b.id;
    });
}

void HudWindow::commit_custom_order() {
    std::vector<std::wstring> nextOrder;
    std::unordered_set<std::wstring> seen;
    nextOrder.reserve(snapshot_.tasks.size() + customOrder_.size());
    for (const auto& t : snapshot_.tasks) {
        if (seen.insert(t.id).second) nextOrder.push_back(t.id);
    }
    for (const auto& oldId : customOrder_) {
        if (nextOrder.size() >= 48) break;
        if (seen.insert(oldId).second) nextOrder.push_back(oldId);
    }
    customOrder_ = std::move(nextOrder);
    save_config();
}

void HudWindow::reset_custom_order() {
    customOrder_.clear();
    save_config();
    trigger_poll_now();
}

void HudWindow::apply_incoming_snapshot(PollSnapshot incoming) {
    unfilteredSnap_ = incoming;
    apply_filters(incoming);
    apply_custom_order(incoming);
    process_state_transitions(incoming);
    snapshot_ = std::move(incoming);
    sample_sys_metrics();

    bool needAnim = (snapshot_.runningCount > 0 || snapshot_.waitingCount > 0 || !flashAlerts_.empty());
    if (needAnim && !animTimerActive_) {
        SetTimer(hwnd_, TIMER_ANIM, 160, nullptr);
        animTimerActive_ = true;
    } else if (!needAnim && animTimerActive_) {
        KillTimer(hwnd_, TIMER_ANIM);
        animTimerActive_ = false;
        pulsePhase_ = 0;
    }
    update_tray_icon_and_tip();
    update_layout_and_render();
}

LRESULT HudWindow::handle_message(UINT msg, WPARAM wp, LPARAM lp) {
    // Re-register tray icon automatically if explorer.exe restarts
    if (msgTaskbarCreated_ != 0 && msg == msgTaskbarCreated_) {
        trayAdded_ = false;
        setup_tray_icon();
        update_tray_icon_and_tip();
        return 0;
    }

    switch (msg) {
    case WM_APP_SNAPSHOT: {
        // Defer applying snapshots while the user is actively dragging a card so nothing shifts under the pointer
        if (reordering_ || pressedRow_ >= 0) {
            hasDeferredSnap_ = true;
            return 0;
        }
        PollSnapshot incoming;
        {
            std::lock_guard<std::mutex> lk(snapMutex_);
            incoming = pendingSnap_;
        }
        apply_incoming_snapshot(std::move(incoming));
        return 0;
    }

    case WM_APP_UPDATE_RESULT:
        handle_update_check_result();
        return 0;

    case WM_DISPLAYCHANGE:
        clamp_window_to_monitor();
        update_layout_and_render();
        return 0;

    case WM_TIMER:
        if (wp == TIMER_ANIM) {
            pulsePhase_ = (pulsePhase_ + 1) % 360;
            update_layout_and_render();
            return 0;
        }
        if (wp == TIMER_TOOLTIP) {
            show_tooltip_now();
            return 0;
        }
        break;

    case WM_HOTKEY:
        if (wp == HOTKEY_TOGGLE_VIS) { toggle_visibility(); return 0; }
        if (wp == HOTKEY_TOGGLE_PIN) {
            cfg_.alwaysOnTop = !cfg_.alwaysOnTop;
            apply_window_flags();
            save_config();
            update_layout_and_render();
            return 0;
        }
        if (wp == HOTKEY_TOGGLE_CT) {
            cfg_.clickThrough = !cfg_.clickThrough;
            apply_window_flags();
            save_config();
            update_layout_and_render();
            return 0;
        }
        if (wp >= HOTKEY_TASK_BASE && wp < HOTKEY_TASK_BASE + 9) {
            int idx = static_cast<int>(wp - HOTKEY_TASK_BASE);
            if (idx >= 0 && idx < static_cast<int>(snapshot_.tasks.size())) {
                on_row_clicked(idx);
            }
            return 0;
        }
        break;

    case WM_APP_TRAY:
        if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) { show_context_menu(true, -1); return 0; }
        if (lp == WM_LBUTTONDBLCLK) {
            if (cfg_.clickThrough) {
                cfg_.clickThrough = false;
                apply_window_flags();
                if (!visible_) visible_ = true;
                ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
                update_layout_and_render();
            } else {
                toggle_visibility();
            }
            return 0;
        }
        break;

    case WM_RBUTTONUP: {
        int rx = GET_X_LPARAM(lp);
        int ry = GET_Y_LPARAM(lp);
        show_context_menu(false, hit_test_row(rx, ry));
        return 0;
    }

    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lp);
        int y = GET_Y_LPARAM(lp);
        if (resizing_) {
            POINT cur{};
            GetCursorPos(&cur);
            int dx = cur.x - resizeStartCursor_.x;
            int dy = cur.y - resizeStartCursor_.y;

            int newCustomW = resizeStartCustomW_;
            if (resizeEdge_ & EDGE_RIGHT) {
                newCustomW = resizeStartCustomW_ + static_cast<int>(std::lround(dx / dpiScale_));
            } else if (resizeEdge_ & EDGE_LEFT) {
                newCustomW = resizeStartCustomW_ - static_cast<int>(std::lround(dx / dpiScale_));
            }
            cfg_.customWidth = std::clamp(newCustomW, 220, 920);

            if ((resizeEdge_ & EDGE_BOTTOM) || (resizeEdge_ & EDGE_TOP)) {
                int signedDy = (resizeEdge_ & EDGE_BOTTOM) ? dy : -dy;
                if (resizeStartHeight_ > 40) {
                    float ratio = static_cast<float>(resizeStartHeight_ + signedDy) /
                                  static_cast<float>(resizeStartHeight_);
                    int newPct = static_cast<int>(std::lround(resizeStartFontPct_ * ratio));
                    cfg_.fontScalePct = std::clamp(newPct, 75, 150);
                }
            }

            compute_layout();

            int nx = resizeStartWinRect_.left;
            int ny = resizeStartWinRect_.top;
            if (resizeEdge_ & EDGE_LEFT) {
                nx = resizeStartWinRect_.right - width_;
            }
            if (resizeEdge_ & EDGE_TOP) {
                ny = resizeStartWinRect_.bottom - height_;
            }

            HWND zAfter = cfg_.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST;
            SetWindowPos(hwnd_, zAfter, nx, ny, width_, height_, SWP_NOACTIVATE);
            update_layout_and_render();
            set_cursor_for_edge(resizeEdge_);
            return 0;
        }
        if (dragging_) {
            POINT cur{};
            GetCursorPos(&cur);
            int nx = dragStartWin_.x + (cur.x - dragStartScreen_.x);
            int ny = dragStartWin_.y + (cur.y - dragStartScreen_.y);
            HWND zAfter = cfg_.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST;
            SetWindowPos(hwnd_, zAfter, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
            return 0;
        }
        if (pressedRow_ >= 0) {
            int thresh = std::max(6, static_cast<int>(std::lround(7.0f * dpiScale_)));
            if (!reordering_) {
                int dist = std::abs(x - pressStartClient_.x) + std::abs(y - pressStartClient_.y);
                if (dist >= thresh && visibleTaskCount_ > 1 && pressedRow_ < visibleTaskCount_) {
                    reordering_ = true;
                    draggingRow_ = pressedRow_;
                    hoverRow_ = draggingRow_;
                    hide_tooltip();
                    SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                    update_layout_and_render();
                }
            }
            if (reordering_ && draggingRow_ >= 0 && draggingRow_ < visibleTaskCount_ &&
                visibleTaskCount_ <= static_cast<int>(snapshot_.tasks.size())) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                bool swapped = false;
                // Asymmetric hysteresis prevents back-and-forth jitter even with variable card heights
                while (draggingRow_ > 0 &&
                       y < cardTops_[static_cast<size_t>(draggingRow_ - 1)] +
                           static_cast<int>(cardHeights_[static_cast<size_t>(draggingRow_ - 1)] * 0.65f)) {
                    std::swap(snapshot_.tasks[static_cast<size_t>(draggingRow_)],
                              snapshot_.tasks[static_cast<size_t>(draggingRow_ - 1)]);
                    --draggingRow_;
                    compute_layout();
                    swapped = true;
                }
                while (draggingRow_ + 1 < visibleTaskCount_ &&
                       y > cardTops_[static_cast<size_t>(draggingRow_ + 1)] +
                           static_cast<int>(cardHeights_[static_cast<size_t>(draggingRow_ + 1)] * 0.35f)) {
                    std::swap(snapshot_.tasks[static_cast<size_t>(draggingRow_)],
                              snapshot_.tasks[static_cast<size_t>(draggingRow_ + 1)]);
                    ++draggingRow_;
                    compute_layout();
                    swapped = true;
                }
                if (swapped) {
                    hoverRow_ = draggingRow_;
                    update_layout_and_render();
                }
            }
            return 0;
        }
        if (!trackingMouse_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            trackingMouse_ = true;
        }
        int ne = hit_test_resize_edge(x, y);
        int nb = (ne == 0) ? hit_test_header_btn(x, y) : 0;
        int nr = (ne == 0 && nb == 0) ? hit_test_row(x, y) : -1;
        if (ne != hoverEdge_ || nb != hoverBtn_ || nr != hoverRow_) {
            hoverEdge_ = ne;
            hoverBtn_ = nb;
            hoverRow_ = nr;
            if (ne != 0) {
                set_cursor_for_edge(ne);
                hide_tooltip();
            } else {
                SetCursor(LoadCursorW(nullptr, (nb != 0 || nr >= 0) ? IDC_HAND : IDC_ARROW));
                schedule_tooltip();
            }
            update_layout_and_render();
        } else if (ne != 0) {
            set_cursor_for_edge(ne);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        trackingMouse_ = false;
        if (hoverEdge_ != 0 || hoverBtn_ != 0 || hoverRow_ != -1) {
            hoverEdge_ = 0;
            hoverBtn_ = 0;
            hoverRow_ = -1;
            hide_tooltip();
            update_layout_and_render();
        }
        return 0;

    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lp);
        int y = GET_Y_LPARAM(lp);
        int edge = hit_test_resize_edge(x, y);
        if (edge != 0) {
            hide_tooltip();
            resizing_ = true;
            resizeEdge_ = edge;
            SetCapture(hwnd_);
            GetCursorPos(&resizeStartCursor_);
            GetWindowRect(hwnd_, &resizeStartWinRect_);
            resizeStartCustomW_ = cfg_.customWidth;
            resizeStartFontPct_ = cfg_.fontScalePct;
            resizeStartHeight_ = height_;
            set_cursor_for_edge(edge);
            return 0;
        }
        int btn = hit_test_header_btn(x, y);
        if (btn == 1) { // Pushpin: toggle Always-On-Top!
            cfg_.alwaysOnTop = !cfg_.alwaysOnTop;
            apply_window_flags();
            save_config();
            schedule_tooltip();
            update_layout_and_render();
            return 0;
        }
        if (btn == 2) { // Click-Through toggle
            cfg_.clickThrough = !cfg_.clickThrough;
            apply_window_flags();
            save_config();
            hide_tooltip();
            update_layout_and_render();
            return 0;
        }
        if (btn == 3) { // Collapse toggle
            cfg_.collapsed = !cfg_.collapsed;
            save_config();
            schedule_tooltip();
            update_layout_and_render();
            return 0;
        }
        if (btn == 4) { // Hide to tray
            hide_tooltip();
            toggle_visibility();
            return 0;
        }
        if (y < headerHeight_) {
            hide_tooltip();
            dragging_ = true;
            SetCapture(hwnd_);
            GetCursorPos(&dragStartScreen_);
            RECT r{};
            GetWindowRect(hwnd_, &r);
            dragStartWin_ = {r.left, r.top};
            return 0;
        }
        int row = hit_test_row(x, y);
        if (row >= 0) {
            hide_tooltip();
            pressedRow_ = row;
            pressStartClient_ = {x, y};
            reordering_ = false;
            draggingRow_ = -1;
            SetCapture(hwnd_);
            return 0;
        }
        return 0;
    }

    case WM_LBUTTONUP:
        if (pressedRow_ >= 0) {
            int clickedRow = pressedRow_;
            bool wasReorder = reordering_;
            pressedRow_ = -1;
            reordering_ = false;
            draggingRow_ = -1;
            ReleaseCapture();

            if (wasReorder) {
                commit_custom_order();
                update_layout_and_render();
            } else {
                on_row_clicked(clickedRow);
            }

            if (hasDeferredSnap_) {
                hasDeferredSnap_ = false;
                PollSnapshot incoming;
                {
                    std::lock_guard<std::mutex> lk(snapMutex_);
                    incoming = pendingSnap_;
                }
                apply_incoming_snapshot(std::move(incoming));
            }
            return 0;
        }
        if (resizing_) {
            resizing_ = false;
            resizeEdge_ = 0;
            ReleaseCapture();
            RECT r{};
            GetWindowRect(hwnd_, &r);
            cfg_.posX = r.left;
            cfg_.posY = r.top;
            save_config();
            update_layout_and_render();
            return 0;
        }
        if (dragging_) {
            dragging_ = false;
            ReleaseCapture();
            RECT r{};
            GetWindowRect(hwnd_, &r);
            cfg_.posX = r.left;
            cfg_.posY = r.top;
            save_config();
            return 0;
        }
        break;

    case WM_CAPTURECHANGED:
        if (reordering_ || pressedRow_ >= 0 || dragging_ || resizing_) {
            bool wasReorder = reordering_;
            dragging_ = false;
            resizing_ = false;
            resizeEdge_ = 0;
            pressedRow_ = -1;
            reordering_ = false;
            draggingRow_ = -1;
            if (wasReorder) commit_custom_order();
            if (hasDeferredSnap_) {
                hasDeferredSnap_ = false;
                PollSnapshot incoming;
                {
                    std::lock_guard<std::mutex> lk(snapMutex_);
                    incoming = pendingSnap_;
                }
                apply_incoming_snapshot(std::move(incoming));
            } else if (wasReorder) {
                update_layout_and_render();
            }
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            if (reordering_) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                return TRUE;
            }
            if (resizing_) {
                set_cursor_for_edge(resizeEdge_);
                return TRUE;
            }
            if (hoverEdge_ != 0) {
                set_cursor_for_edge(hoverEdge_);
                return TRUE;
            }
            if (hoverBtn_ != 0 || hoverRow_ >= 0) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;

    case WM_DPICHANGED: {
        UINT newDpi = HIWORD(wp);
        if (newDpi > 0) dpiScale_ = static_cast<float>(newDpi) / 96.0f;
        clamp_window_to_monitor();
        update_layout_and_render();
        return 0;
    }

    case WM_COMMAND: {
        UINT id = LOWORD(wp);
        if (id >= IDM_QUICK_SWITCH_BASE && id < IDM_QUICK_SWITCH_BASE + 9) {
            size_t qIdx = static_cast<size_t>(id - IDM_QUICK_SWITCH_BASE);
            if (qIdx < quickSwitchTaskIds_.size()) {
                const std::wstring& targetId = quickSwitchTaskIds_[qIdx];
                for (int i = 0; i < static_cast<int>(snapshot_.tasks.size()); ++i) {
                    if (snapshot_.tasks[static_cast<size_t>(i)].id == targetId) {
                        on_row_clicked(i);
                        break;
                    }
                }
            }
            return 0;
        }
        switch (id) {
        case IDM_TOGGLE_MUTE_CARD:
            toggle_task_mute(contextMenuTaskId_);
            break;
        case IDM_FILTER_CODEX:
            cfg_.showCodex = !cfg_.showCodex;
            save_config();
            apply_incoming_snapshot(unfilteredSnap_);
            break;
        case IDM_FILTER_AGY:
            cfg_.showAntigravity = !cfg_.showAntigravity;
            save_config();
            apply_incoming_snapshot(unfilteredSnap_);
            break;
        case IDM_FILTER_CLAUDE:
            cfg_.showClaude = !cfg_.showClaude;
            save_config();
            apply_incoming_snapshot(unfilteredSnap_);
            break;
        case IDM_FILTER_ACTIVE_ONLY:
            cfg_.activeOnly = !cfg_.activeOnly;
            save_config();
            apply_incoming_snapshot(unfilteredSnap_);
            break;
        case IDM_TOGGLE_VIS: toggle_visibility(); break;
        case IDM_TOGGLE_PIN:
            cfg_.alwaysOnTop = !cfg_.alwaysOnTop;
            apply_window_flags();
            save_config();
            update_layout_and_render();
            break;
        case IDM_TOGGLE_CT:
            cfg_.clickThrough = !cfg_.clickThrough;
            apply_window_flags();
            save_config();
            update_layout_and_render();
            break;
        case IDM_TOGGLE_COLLAPSE:
            cfg_.collapsed = !cfg_.collapsed;
            save_config();
            update_layout_and_render();
            break;
        case IDM_FONT_SMALL: cfg_.fontScalePct = 90;  save_config(); update_layout_and_render(); break;
        case IDM_FONT_MED:   cfg_.fontScalePct = 100; save_config(); update_layout_and_render(); break;
        case IDM_FONT_LARGE: cfg_.fontScalePct = 115; save_config(); update_layout_and_render(); break;
        case IDM_LANG_AUTO:
        case IDM_LANG_ZH:
        case IDM_LANG_EN:
            {
                std::lock_guard<std::mutex> lk(snapMutex_);
                cfg_.langMode = (id == IDM_LANG_ZH) ? 1 : (id == IDM_LANG_EN ? 2 : 0);
            }
            save_config();
            update_tray_icon_and_tip();
            trigger_poll_now();
            update_layout_and_render();
            break;
        case IDM_OPACITY_95: cfg_.opacity = 242; save_config(); update_layout_and_render(); break;
        case IDM_OPACITY_88: cfg_.opacity = 224; save_config(); update_layout_and_render(); break;
        case IDM_OPACITY_78: cfg_.opacity = 199; save_config(); update_layout_and_render(); break;
        case IDM_OPACITY_65: cfg_.opacity = 166; save_config(); update_layout_and_render(); break;
        case IDM_OPACITY_50: cfg_.opacity = 128; save_config(); update_layout_and_render(); break;
        case IDM_TOGGLE_RECENT:
            {
                std::lock_guard<std::mutex> lk(snapMutex_);
                cfg_.showRecent = !cfg_.showRecent;
            }
            save_config();
            trigger_poll_now();
            break;
        case IDM_TOGGLE_VSCODE:
            {
                std::lock_guard<std::mutex> lk(snapMutex_);
                cfg_.includeVscode = !cfg_.includeVscode;
            }
            save_config();
            trigger_poll_now();
            break;
        case IDM_TOGGLE_AUTOSTART:
            set_autostart(!is_autostart_enabled());
            break;
        case IDM_CREATE_SHORTCUT: {
            const bool zh = resolve_is_chinese(cfg_.langMode);
            if (create_desktop_shortcut()) {
                show_tray_balloon(L"AgentPulse",
                                  tr(zh, L"已创建桌面快捷方式 (AgentPulse.lnk)",
                                         L"Desktop shortcut created (AgentPulse.lnk)"));
            }
            break;
        }
        case IDM_TOGGLE_SOUND:
            cfg_.soundAlert = !cfg_.soundAlert;
            save_config();
            break;
        case IDM_TOGGLE_NOTIFY:
            cfg_.nativeNotify = !cfg_.nativeNotify;
            save_config();
            break;
        case IDM_CHECK_UPDATE:
            start_update_check();
            break;
        case IDM_REFRESH: trigger_poll_now(); break;
        case IDM_RESET_ORDER: reset_custom_order(); break;
        case IDM_RESET_POS: reset_position(); break;
        case IDM_EXIT: DestroyWindow(hwnd_); break;
        }
        return 0;
    }

    case WM_ENDSESSION:
        if (wp) save_config();
        return 0;

    case WM_DESTROY:
        UnregisterHotKey(hwnd_, HOTKEY_TOGGLE_VIS);
        UnregisterHotKey(hwnd_, HOTKEY_TOGGLE_CT);
        UnregisterHotKey(hwnd_, HOTKEY_TOGGLE_PIN);
        for (int i = 0; i < 9; ++i) {
            UnregisterHotKey(hwnd_, HOTKEY_TASK_BASE + i);
        }
        if (animTimerActive_) KillTimer(hwnd_, TIMER_ANIM);
        destroy_toast_window();
        remove_tray_icon();
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd_, msg, wp, lp);
}

void HudWindow::ensure_toast_window() {
    if (toastHwnd_ && IsWindow(toastHwnd_)) return;
    if (!toastClassRegistered_) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &HudWindow::toast_wnd_proc;
        wc.hInstance = hInst_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"AgentPulseToastWindow";
        RegisterClassExW(&wc);
        toastClassRegistered_ = true;
    }
    toastHwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        L"AgentPulseToastWindow",
        L"",
        WS_POPUP,
        0, 0, 10, 10,
        nullptr, nullptr, hInst_, this);
}

void HudWindow::destroy_toast_window() {
    if (toastOldBmp_ && toastMemDc_) {
        SelectObject(toastMemDc_, toastOldBmp_);
        toastOldBmp_ = nullptr;
    }
    if (toastDibBmp_) {
        DeleteObject(toastDibBmp_);
        toastDibBmp_ = nullptr;
    }
    if (toastMemDc_) {
        DeleteDC(toastMemDc_);
        toastMemDc_ = nullptr;
    }
    toastDibBits_ = nullptr;
    toastDibW_ = 0;
    toastDibH_ = 0;
    if (toastHwnd_) {
        DestroyWindow(toastHwnd_);
        toastHwnd_ = nullptr;
    }
    toasts_.clear();
}

void HudWindow::push_toast(const AgentTask& task, const std::wstring& body, uint32_t accentHex, int reason) {
    if (!hwnd_ || !d2dFactory_ || !d2dRt_) return;

    // Replace any existing toast for the same task so it never duplicates
    for (auto it = toasts_.begin(); it != toasts_.end(); ) {
        if (it->taskId == task.id) it = toasts_.erase(it);
        else ++it;
    }

    ToastBubble b;
    b.taskId = task.id;
    b.kind = task.kind;
    b.title = truncate_text(!task.summary.empty() ? task.summary : task.projectName, 26);
    if (b.title.empty()) b.title = L"AgentPulse";
    b.body = truncate_text(body, 36);
    b.accentHex = accentHex;
    b.reason = reason;
    toasts_.push_back(std::move(b));

    ensure_toast_window();
    render_toasts();
}

void HudWindow::dismiss_toast(size_t idx) {
    if (idx >= toasts_.size()) return;
    toasts_.erase(toasts_.begin() + static_cast<ptrdiff_t>(idx));
    toastHoverIdx_ = -1;
    toastHoverClose_ = false;
    render_toasts();
}

void HudWindow::dismiss_toast_for_task(const std::wstring& taskId) {
    bool removed = false;
    for (auto it = toasts_.begin(); it != toasts_.end(); ) {
        if (it->taskId == taskId) {
            it = toasts_.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    if (removed) {
        toastHoverIdx_ = -1;
        toastHoverClose_ = false;
    }
}

LRESULT CALLBACK HudWindow::toast_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    HudWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<HudWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->toastHwnd_ = hwnd;
    } else {
        self = reinterpret_cast<HudWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->handle_toast_message(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT HudWindow::handle_toast_message(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEMOVE: {
        if (!toastTrackingMouse_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, toastHwnd_, 0};
            TrackMouseEvent(&tme);
            toastTrackingMouse_ = true;
        }
        int mx = GET_X_LPARAM(lp);
        int my = GET_Y_LPARAM(lp);
        int newIdx = -1;
        bool newClose = false;
        for (size_t i = 0; i < toasts_.size(); ++i) {
            POINT pt{mx, my};
            if (PtInRect(&toasts_[i].cardRc, pt)) {
                newIdx = static_cast<int>(i);
                newClose = (PtInRect(&toasts_[i].closeRc, pt) != FALSE);
                break;
            }
        }
        if (newIdx != toastHoverIdx_ || newClose != toastHoverClose_) {
            toastHoverIdx_ = newIdx;
            toastHoverClose_ = newClose;
            render_toasts();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        toastTrackingMouse_ = false;
        if (toastHoverIdx_ != -1 || toastHoverClose_) {
            toastHoverIdx_ = -1;
            toastHoverClose_ = false;
            render_toasts();
        }
        return 0;
    case WM_LBUTTONUP: {
        int mx = GET_X_LPARAM(lp);
        int my = GET_Y_LPARAM(lp);
        POINT pt{mx, my};
        for (size_t i = 0; i < toasts_.size(); ++i) {
            if (PtInRect(&toasts_[i].cardRc, pt)) {
                if (PtInRect(&toasts_[i].closeRc, pt)) {
                    // Manual dismiss X: keep reminder state on main HUD intact!
                    dismiss_toast(i);
                } else {
                    std::wstring targetId = toasts_[i].taskId;
                    dismiss_toast(i);
                    for (int r = 0; r < static_cast<int>(snapshot_.tasks.size()); ++r) {
                        if (snapshot_.tasks[static_cast<size_t>(r)].id == targetId) {
                            on_row_clicked(r);
                            break;
                        }
                    }
                }
                return 0;
            }
        }
        return 0;
    }
    case WM_SETCURSOR:
        if (toastHoverIdx_ >= 0) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    }
    return DefWindowProcW(toastHwnd_, msg, wp, lp);
}

void HudWindow::render_toasts() {
    if (toasts_.empty() || !visible_ || cfg_.collapsed || !IsWindowVisible(hwnd_)) {
        if (toastHwnd_ && IsWindow(toastHwnd_)) {
            ShowWindow(toastHwnd_, SW_HIDE);
        }
        toastHoverIdx_ = -1;
        toastHoverClose_ = false;
        return;
    }

    if (!toastHwnd_ || !IsWindow(toastHwnd_) || !d2dRt_) return;

    const float s = dpiScale_ * (static_cast<float>(cfg_.fontScalePct) / 100.0f);
    const float cardW = 264.0f * s;
    const float pad = 4.0f * s;
    const float tailW = 7.0f * s;
    const int winW = std::max(1, static_cast<int>(std::ceil(cardW + tailW + pad * 2.0f)));
    const int winH = std::max(1, height_);

    // Build list of visible (toastIndex, rowIndex) pairs so every bubble locks onto its exact card row
    std::vector<std::pair<size_t, int>> visiblePairs;
    visiblePairs.reserve(toasts_.size());
    for (size_t i = 0; i < toasts_.size(); ++i) {
        toasts_[i].cardRc = {0, 0, 0, 0};
        toasts_[i].closeRc = {0, 0, 0, 0};
        for (int r = 0; r < visibleTaskCount_ && r < static_cast<int>(snapshot_.tasks.size()) &&
                        r < static_cast<int>(cardTops_.size()) && r < static_cast<int>(cardHeights_.size()); ++r) {
            if (snapshot_.tasks[static_cast<size_t>(r)].id == toasts_[i].taskId) {
                visiblePairs.emplace_back(i, r);
                break;
            }
        }
    }
    if (visiblePairs.empty()) {
        ShowWindow(toastHwnd_, SW_HIDE);
        return;
    }

    // Position on the LEFT side of the main HUD; flip to RIGHT if insufficient space on monitor
    RECT hudRc{};
    GetWindowRect(hwnd_, &hudRc);
    HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    int sideGap = static_cast<int>(std::round(2.0f * s));
    bool onLeft = true;
    int posX = hudRc.left - winW - sideGap;
    if (posX < mi.rcWork.left) {
        posX = hudRc.right + sideGap;
        onLeft = false;
    }
    int posY = hudRc.top;

    // Ensure DIB matches toast window dimensions
    if (toastDibW_ != winW || toastDibH_ != winH || !toastMemDc_ || !toastDibBmp_) {
        if (!toastMemDc_) {
            HDC screenDc = GetDC(nullptr);
            toastMemDc_ = CreateCompatibleDC(screenDc);
            ReleaseDC(nullptr, screenDc);
        }
        if (toastOldBmp_) { SelectObject(toastMemDc_, toastOldBmp_); toastOldBmp_ = nullptr; }
        if (toastDibBmp_) { DeleteObject(toastDibBmp_); toastDibBmp_ = nullptr; }
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = winW;
        bmi.bmiHeader.biHeight = -winH;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        toastDibBmp_ = CreateDIBSection(toastMemDc_, &bmi, DIB_RGB_COLORS, &toastDibBits_, nullptr, 0);
        if (!toastDibBmp_) return;
        toastOldBmp_ = static_cast<HBITMAP>(SelectObject(toastMemDc_, toastDibBmp_));
        toastDibW_ = winW;
        toastDibH_ = winH;
    }
    std::memset(toastDibBits_, 0, static_cast<size_t>(winW) * static_cast<size_t>(winH) * 4);

    RECT bindRc{0, 0, winW, winH};
    if (FAILED(d2dRt_->BindDC(toastMemDc_, &bindRc))) return;

    d2dRt_->BeginDraw();
    d2dRt_->Clear(D2D1::ColorF(0, 0, 0, 0));

    ID2D1SolidColorBrush* br = nullptr;
    d2dRt_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &br);
    if (br) {
        const float boxLeft = onLeft ? pad : (pad + tailW);
        for (const auto& [i, rowIdx] : visiblePairs) {
            auto& b = toasts_[i];
            float rowTop = static_cast<float>(cardTops_[static_cast<size_t>(rowIdx)]);
            float rowH = static_cast<float>(cardHeights_[static_cast<size_t>(rowIdx)]);
            float cardH = std::min(rowH, 56.0f * s);
            float rowMidY = rowTop + rowH * 0.5f;
            float y = std::clamp(rowMidY - cardH * 0.5f, pad, static_cast<float>(winH) - cardH - pad);

            D2D1_RECT_F rc = D2D1::RectF(boxLeft, y, boxLeft + cardW, y + cardH);
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, 11.0f * s, 11.0f * s);
            bool hoverCard = (static_cast<int>(i) == toastHoverIdx_);
            bool hoverX = hoverCard && toastHoverClose_;

            b.cardRc = {static_cast<LONG>(rc.left), static_cast<LONG>(rc.top),
                        static_cast<LONG>(rc.right), static_cast<LONG>(rc.bottom)};

            // Frosted Apple dark glass background
            float bgAlpha = std::clamp(static_cast<float>(cfg_.opacity) / 255.0f, 0.74f, 0.96f);
            br->SetColor(rgba(22, 24, 30, hoverCard ? std::min(0.98f, bgAlpha + 0.05f) : bgAlpha));
            d2dRt_->FillRoundedRectangle(rr, br);

            // Subtle accent wash
            br->SetColor(hex_col(b.accentHex, hoverCard ? 0.16f : 0.10f));
            d2dRt_->FillRoundedRectangle(rr, br);

            // Crisp border
            br->SetColor(hex_col(b.accentHex, hoverCard ? 0.72f : 0.48f));
            d2dRt_->DrawRoundedRectangle(rr, br, 1.15f);

            // Subtle connector dot/arrow pointing toward the matching task card row
            float ptrY = y + cardH * 0.5f;
            float ptrX = onLeft ? (rc.right + 4.0f * s) : (rc.left - 4.0f * s);
            br->SetColor(hex_col(b.accentHex, 0.85f));
            d2dRt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ptrX, ptrY), 2.8f * s, 2.8f * s), br);

            // Official brand logo
            float logoSz = 19.0f * s;
            float lx = rc.left + 11.0f * s;
            float ly = rc.top + (cardH - logoSz) * 0.5f;
            if (b.kind == AgentKind::Antigravity) draw_antigravity_logo(d2dRt_, lx, ly, logoSz);
            else if (b.kind == AgentKind::Claude) draw_claude_logo(d2dRt_, lx, ly, logoSz);
            else draw_codex_logo(d2dRt_, lx, ly, logoSz);

            // Close (X) button hit rect (vertically centered near right edge)
            float xBtnSz = 18.0f * s;
            float xTop = rc.top + 8.0f * s;
            D2D1_RECT_F xRc = D2D1::RectF(rc.right - 8.0f * s - xBtnSz,
                                          xTop,
                                          rc.right - 8.0f * s,
                                          xTop + xBtnSz);
            b.closeRc = {static_cast<LONG>(xRc.left - 2.0f * s), static_cast<LONG>(xRc.top - 2.0f * s),
                         static_cast<LONG>(xRc.right + 2.0f * s), static_cast<LONG>(xRc.bottom + 2.0f * s)};
            if (hoverX) {
                br->SetColor(rgba(255, 255, 255, 0.22f));
                d2dRt_->FillEllipse(D2D1::Ellipse(
                    D2D1::Point2F((xRc.left + xRc.right) * 0.5f, (xRc.top + xRc.bottom) * 0.5f),
                    xBtnSz * 0.5f, xBtnSz * 0.5f), br);
            }
            draw_close_icon(d2dRt_, xRc, hoverX ? 0.98f : 0.62f);

            // Title (line 1)
            float textLeft = lx + logoSz + 9.0f * s;
            float line1Top = rc.top + (cardH * 0.5f - 19.0f * s);
            if (line1Top < rc.top + 6.0f * s) line1Top = rc.top + 6.0f * s;
            D2D1_RECT_F titleRc = D2D1::RectF(textLeft, line1Top,
                                              xRc.left - 4.0f * s, line1Top + 20.0f * s);
            br->SetColor(rgba(255, 255, 255, 0.96f));
            if (tfTitle_) {
                d2dRt_->DrawTextW(b.title.c_str(), static_cast<UINT32>(b.title.size()),
                                  tfTitle_, titleRc, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }

            // Body (line 2)
            D2D1_RECT_F bodyRc = D2D1::RectF(textLeft, line1Top + 19.0f * s,
                                             rc.right - 10.0f * s, rc.bottom - 5.0f * s);
            br->SetColor(hex_col(b.accentHex, 0.90f));
            if (tfSub_) {
                d2dRt_->DrawTextW(b.body.c_str(), static_cast<UINT32>(b.body.size()),
                                  tfSub_, bodyRc, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }
        br->Release();
    }
    d2dRt_->EndDraw();

    POINT ptDst{posX, posY};
    SIZE szWnd{winW, winH};
    POINT ptSrc{0, 0};
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(toastHwnd_, nullptr, &ptDst, &szWnd, toastMemDc_, &ptSrc, 0, &bf, ULW_ALPHA);
    SetWindowPos(toastHwnd_, HWND_TOPMOST, posX, posY, winW, winH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

int HudWindow::run_message_loop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

} // namespace ap
