#pragma once

#include "trends_types.h"
#include <M5Unified.hpp>
#include <string>
#include <vector>

// Screen geometry for M5Stack PaperS3 in portrait mode (rotation 0: 540x960)
constexpr int kScreenW = 540;
constexpr int kScreenH = 960;
constexpr int kStatusBarH = 54;
constexpr int kSubBarY = 54;
constexpr int kSubBarH = 48;
constexpr int kContentY = 102;
constexpr int kNavBarH = 62;
constexpr int kNavBarY = kScreenH - kNavBarH;  // 898
constexpr int kContentH = kNavBarY - kContentY;  // 796
constexpr int kTrendsPerPage = 6;
constexpr int kTrendCardH = kContentH / kTrendsPerPage;  // 132

class PaperUi {
public:
    bool init();

    // Render paginated live X Trends list with 8-hour sparklines
    void render_list(const StatusInfo& status,
                     TrendRegion active_region,
                     const std::vector<XTrend>& trends,
                     int page_idx,
                     const std::string& overlay_msg,
                     bool full_refresh = false);

    // Render full-screen Trend Spotlight with large 8-hour rank chart & scannable QR code
    void render_detail(const StatusInfo& status,
                       TrendRegion active_region,
                       const XTrend& trend,
                       int trend_idx,
                       int total_trends,
                       bool full_refresh = false);

    // Fast partial refresh for top status bar only (no flicker on reading content)
    void update_status_bar_only(const StatusInfo& status);

private:
    M5Canvas canvas_{&M5.Display};
    int partial_refresh_count_ = 0;

    void draw_status_bar(const StatusInfo& status);
    void draw_wifi_icon(int cx, int cy, int bars, bool connected);
    void draw_battery_icon(int x, int y, int pct, bool charging, bool usb);
    void draw_region_tabs(TrendRegion active_region);
    void draw_sparkline(int x, int y, int w, int h, const std::vector<SparkPoint>& pts);
    void draw_large_chart(int x, int y, int w, int h, const XTrend& trend);
    void draw_bottom_nav(int cur_idx, int total_count, const char* counter_prefix,
                         const char* left_label, const char* center_hint, const char* right_label);
    void draw_overlay_card(const std::string& msg);
    void push_full(bool force_quality);
    std::vector<std::string> wrap_text(const std::string& text, int max_width, int max_lines = 0);
};
