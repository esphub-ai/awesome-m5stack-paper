#pragma once

#include "hn_types.h"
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
constexpr int kStoriesPerPage = 6;
constexpr int kStoryCardH = kContentH / kStoriesPerPage;  // 132

enum class DetailLineKind : uint8_t {
    TITLE,
    META,
    URL,
    BODY,
    COMMENT_HEADER,
    COMMENT_BODY,
    DIVIDER,
    SPACER,
};

struct DetailLine {
    DetailLineKind kind;
    std::string text;
    int height = 24;
};

struct DetailPage {
    size_t start_idx = 0;
    size_t end_idx = 0;
};

class PaperUi {
public:
    bool init();

    // Render full story list view
    void render_list(const StatusInfo& status,
                     HnFeed active_feed,
                     const std::vector<HnStory>& stories,
                     int page_idx,
                     const std::string& overlay_msg,
                     bool full_refresh = false);

    // Pre-layout detail view lines & pages whenever a story or its comments change
    void build_detail_layout(const HnStory& story,
                             const std::vector<HnComment>& comments,
                             bool comments_loading,
                             const std::string& comments_err,
                             int64_t server_epoch);

    int detail_page_count() const {
        return detail_pages_.empty() ? 1 : static_cast<int>(detail_pages_.size());
    }

    // Render story detail & comments page
    void render_detail(const StatusInfo& status,
                       const HnStory& story,
                       int page_idx,
                       bool full_refresh = false);

    // Fast partial refresh for top status bar only (no flicker on reading content)
    void update_status_bar_only(const StatusInfo& status);

private:
    M5Canvas canvas_{&M5.Display};
    int partial_refresh_count_ = 0;
    std::vector<DetailLine> detail_lines_;
    std::vector<DetailPage> detail_pages_;

    void draw_status_bar(const StatusInfo& status);
    void draw_wifi_icon(int cx, int cy, int bars, bool connected);
    void draw_battery_icon(int x, int y, int pct, bool charging, bool usb);
    void draw_feed_tabs(HnFeed active_feed);
    void draw_bottom_nav(int page_idx, int total_pages, const char* left_label, const char* center_hint, const char* right_label);
    void draw_overlay_card(const std::string& msg);
    void push_full(bool force_quality);
    std::vector<std::string> wrap_text(const std::string& text, int max_width, int max_lines = 0);
};
