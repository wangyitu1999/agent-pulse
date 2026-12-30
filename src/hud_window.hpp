#pragma once

#include "tracker.hpp"
#include "types.hpp"
#include "updater.hpp"

#include <atomic>
#include <d2d1.h>
#include <dwrite.h>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <windows.h>
#include <shellapi.h>

namespace ap {

class HudWindow {
public:
    HudWindow();
    ~HudWindow();

    bool create(HINSTANCE hInst);
    int run_message_loop();

    // Render current live snapshot (or privacy-safe demo data) to a PNG file
    static bool render_preview_png(const std::wstring& outPngPath, int overrideLogicalWidth = 0,
                                   bool useDemoData = false, int langOverride = -1);

private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle_message(UINT msg, WPARAM wp, LPARAM lp);

    bool init_d2d();
    void release_d2d();
    void rebuild_text_formats();
    void release_text_formats();

    void load_config();
    void save_config();
    bool is_autostart_enabled() const;
    void set_autostart(bool enable);
    bool create_desktop_shortcut();
    void show_tray_balloon(const std::wstring& title, const std::wstring& body,
                           DWORD infoFlags = NIIF_INFO | NIIF_NOSOUND);

    // Row-aligned side bubble alerts (persistent until clicked, window focused, state changes, or manual X)
    void push_toast(const AgentTask& task, const std::wstring& body, uint32_t accentHex, int reason);
    void dismiss_toast(size_t idx);
    void dismiss_toast_for_task(const std::wstring& taskId);
    void ensure_toast_window();
    void destroy_toast_window();
    void render_toasts();
    static LRESULT CALLBACK toast_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle_toast_message(UINT msg, WPARAM wp, LPARAM lp);

    void start_poller();
    void stop_poller();
    void trigger_poll_now();

    void setup_tray_icon();
    void remove_tray_icon();
    void setup_tooltip();
    void schedule_tooltip();
    void show_tooltip_now();
    void hide_tooltip();
    HICON create_tray_icon(bool hasWaiting, bool hasRunning);
    void update_tray_icon_and_tip();
    void show_context_menu(bool fromTray = false, int contextRow = -1);

    void apply_window_flags();
    void clamp_window_to_monitor();
    void apply_filters(PollSnapshot& snap) const;
    void apply_custom_order(PollSnapshot& snap);
    void commit_custom_order();
    void reset_custom_order();
    bool is_task_muted(const std::wstring& taskId) const;
    void toggle_task_mute(const std::wstring& taskId);
    void start_update_check();
    void handle_update_check_result();
    void apply_incoming_snapshot(PollSnapshot incoming);
    void process_state_transitions(const PollSnapshot& next);
    void sample_sys_metrics();
    void toggle_visibility();
    void reset_position();
    void compute_layout();
    void render_to_dc(HDC hdc, int w, int h);
    void update_layout_and_render();
    void ensure_dib(int w, int h);
    void release_dib();

    // Vector Apple-style icons & official brand logos drawn in Direct2D
    void draw_codex_logo(ID2D1RenderTarget* rt, float x, float y, float size);
    void draw_antigravity_logo(ID2D1RenderTarget* rt, float x, float y, float size);
    void draw_claude_logo(ID2D1RenderTarget* rt, float x, float y, float size);
    void draw_pushpin_icon(ID2D1RenderTarget* rt, D2D1_RECT_F rc, bool pinned, float alpha);
    void draw_ghost_icon(ID2D1RenderTarget* rt, D2D1_RECT_F rc, bool active, float alpha);
    void draw_chevron_icon(ID2D1RenderTarget* rt, D2D1_RECT_F rc, bool collapsed, float alpha);
    void draw_close_icon(ID2D1RenderTarget* rt, D2D1_RECT_F rc, float alpha);
    void draw_arrow_icon(ID2D1RenderTarget* rt, float cx, float cy, float size, D2D1_COLOR_F col);

    int hit_test_row(int x, int y) const;
    int hit_test_header_btn(int x, int y) const; // 0=none, 1=pin, 2=clickthrough, 3=collapse, 4=hide
    int hit_test_resize_edge(int x, int y) const; // bitmask: 1=L, 2=R, 4=T, 8=B
    void set_cursor_for_edge(int edge) const;
    void on_row_clicked(int rowIdx);

    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;

    // Direct2D / DirectWrite resources (zero GDI+ blurriness)
    ID2D1Factory* d2dFactory_ = nullptr;
    ID2D1DCRenderTarget* d2dRt_ = nullptr;
    IDWriteFactory* dwriteFactory_ = nullptr;
    ID2D1PathGeometry* codexGeo_ = nullptr;
    ID2D1PathGeometry* agyGeo_ = nullptr;
    ID2D1PathGeometry* claudeGeo_ = nullptr;
    IDWriteTextFormat* tfBrand_ = nullptr;
    IDWriteTextFormat* tfHeaderPill_ = nullptr;
    IDWriteTextFormat* tfTitle_ = nullptr;
    IDWriteTextFormat* tfStatus_ = nullptr;
    IDWriteTextFormat* tfSub_ = nullptr;
    IDWriteTextFormat* tfSubRight_ = nullptr;
    IDWriteTextFormat* tfBadge_ = nullptr;
    IDWriteTextFormat* tfCenter_ = nullptr;
    float lastFormatScale_ = 0.0f;

    AppConfig cfg_;
    std::wstring configPath_;

    // Snapshot shared with worker thread
    std::mutex snapMutex_;
    PollSnapshot snapshot_;
    PollSnapshot unfilteredSnap_;
    PollSnapshot pendingSnap_;
    std::thread pollerThread_;
    HANDLE stopEvent_ = nullptr;
    HANDLE wakeEvent_ = nullptr;
    std::atomic<bool> running_{false};

    // UI geometry
    int width_ = 450;
    int height_ = 120;
    float dpiScale_ = 1.0f;
    int hoverRow_ = -1;
    int hoverBtn_ = 0;
    int hoverEdge_ = 0;
    bool trackingMouse_ = false;
    bool dragging_ = false;
    POINT dragStartScreen_{};
    POINT dragStartWin_{};
    bool resizing_ = false;
    int resizeEdge_ = 0;
    POINT resizeStartCursor_{};
    RECT resizeStartWinRect_{};
    int resizeStartCustomW_ = 460;
    int resizeStartFontPct_ = 100;
    int resizeStartHeight_ = 120;
    // Task card drag-to-reorder state (keeps single click crisp while allowing smooth vertical reorder)
    int pressedRow_ = -1;
    POINT pressStartClient_{};
    bool reordering_ = false;
    int draggingRow_ = -1;
    bool hasDeferredSnap_ = false;
    std::vector<std::wstring> customOrder_;
    std::unordered_set<std::wstring> mutedTasks_;
    std::wstring contextMenuTaskId_;
    std::vector<std::wstring> quickSwitchTaskIds_;
    std::unordered_map<DWORD, std::wstring> pidLastTaskId_;
    bool visible_ = true;
    int pulsePhase_ = 0;
    bool animTimerActive_ = false;

    // Header button rects (client px)
    RECT btnPin_{};
    RECT btnClickThrough_{};
    RECT btnCollapse_{};
    RECT btnHide_{};
    enum class UiTier {
        Mini = 0,     // < 340px: 1-line ultra-compact strip (Logo + Title + State)
        Compact = 1,  // 340..459px: 2-line compact (Logo icon + Title / Model + Progress)
        Standard = 2, // 460..619px: 2-line full brand capsule ([Logo + Name] + Title / Model · Project + Progress)
        Wide = 3      // >= 620px: spacious pro card (+ Git branch + inline subagent pills row!)
    };

    UiTier current_tier() const;
    int headerHeight_ = 44;
    int cardGap_ = 6;
    int cardTopOffset_ = 50;
    int visibleTaskCount_ = 0;
    std::vector<int> cardTops_;
    std::vector<int> cardHeights_;

    // Cached layered window 32-bit premultiplied ARGB DIB
    HDC memDc_ = nullptr;
    HBITMAP dibBmp_ = nullptr;
    HBITMAP oldBmp_ = nullptr;
    void* dibBits_ = nullptr;
    int dibW_ = 0;
    int dibH_ = 0;

    // Alert / transition flash state
    struct FlashAlert {
        ULONGLONG untilMs = 0;
        bool isWaiting = false; // true = amber waiting alert, false = emerald done alert
    };
    std::unordered_map<std::wstring, TaskStatus> prevTaskStatus_;
    std::unordered_map<std::wstring, bool> prevTaskStalled_;
    std::unordered_map<std::wstring, FlashAlert> flashAlerts_;
    std::unordered_set<std::wstring> unreadDone_;
    bool hasInitializedStates_ = false;
    int justFinishedCount_ = 0;

    // On-demand update check state (only triggered by user menu click)
    std::atomic<bool> updateCheckInFlight_{false};
    std::mutex updateMutex_;
    UpdateCheckResult pendingUpdateResult_;

    // Live AgentPulse self CPU % & Private RAM MB telemetry (shown in top header bar)
    ULONGLONG prevProcCpuTime_ = 0;
    ULONGLONG prevWallTime_ = 0;
    DWORD cpuCoreCount_ = 1;
    bool hasCpuSample_ = false;
    double selfCpuPct_ = 0.0;
    double selfRamMb_ = 0.0;

    // Tray icon
    HICON trayIcon_ = nullptr;
    int lastTrayState_ = -1;
    bool trayAdded_ = false;
    UINT msgTaskbarCreated_ = 0;

    // Custom Apple Glass Floating Tooltip popup (renders directly under mouse / button!)
    HWND tooltipHwnd_ = nullptr;
    std::wstring tooltipText_;
    POINT tooltipAnchorScreen_{};
    bool tooltipVisible_ = false;
    bool tooltipTimerActive_ = false;
    HDC tipMemDc_ = nullptr;
    HBITMAP tipDibBmp_ = nullptr;
    HBITMAP tipOldBmp_ = nullptr;
    void* tipDibBits_ = nullptr;
    int tipDibW_ = 0;
    int tipDibH_ = 0;
    IDWriteTextFormat* tfTooltip_ = nullptr;

    // Custom Apple Glass row-aligned side bubble alerts
    struct ToastBubble {
        std::wstring taskId;
        AgentKind kind = AgentKind::Antigravity;
        std::wstring title;
        std::wstring body;
        uint32_t accentHex = 0x30D158;
        int reason = 0; // 0 = Done, 1 = Waiting, 2 = Stalled
        RECT cardRc{};
        RECT closeRc{};
    };
    HWND toastHwnd_ = nullptr;
    HDC toastMemDc_ = nullptr;
    HBITMAP toastDibBmp_ = nullptr;
    HBITMAP toastOldBmp_ = nullptr;
    void* toastDibBits_ = nullptr;
    int toastDibW_ = 0;
    int toastDibH_ = 0;
    std::vector<ToastBubble> toasts_;
    int toastHoverIdx_ = -1;
    bool toastHoverClose_ = false;
    bool toastTrackingMouse_ = false;
    bool toastClassRegistered_ = false;
};

} // namespace ap
