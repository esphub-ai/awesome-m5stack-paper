#include "ui.h"
#include "hn_api.h"

#include <algorithm>
#include <cstdio>

namespace {

constexpr uint32_t kColBlack     = 0x000000U;
constexpr uint32_t kColDarkGray  = 0x333333U;
constexpr uint32_t kColMidGray   = 0x666666U;
constexpr uint32_t kColLineGray  = 0xBBBBBBU;
constexpr uint32_t kColLightGray = 0xE6E6E6U;
constexpr uint32_t kColWhite     = 0xFFFFFFU;

constexpr int kFullRefreshInterval = 6;

}  // namespace

bool PaperUi::init() {
    canvas_.setPsram(true);
    canvas_.setColorDepth(4);
    if (!canvas_.createSprite(kScreenW, kScreenH)) {
        return false;
    }
    canvas_.fillSprite(kColWhite);
    return true;
}

void PaperUi::push_full(bool force_quality) {
    bool use_quality = force_quality || (partial_refresh_count_ >= kFullRefreshInterval);
    if (use_quality) {
        M5.Display.setEpdMode(epd_mode_t::epd_quality);
        partial_refresh_count_ = 0;
    } else {
        M5.Display.setEpdMode(epd_mode_t::epd_text);
        partial_refresh_count_++;
    }
    M5.Display.waitDisplay();
    canvas_.pushSprite(0, 0);
    M5.Display.display();
}

void PaperUi::draw_wifi_icon(int cx, int cy, int bars, bool connected) {
    // Draw 3 concentric upper arcs + base dot centered at (cx, cy + 8)
    int base_y = cy + 8;
    if (!connected) {
        // Draw faint arcs + crisp slash
        canvas_.drawArc(cx, base_y, 13, 12, 225, 315, kColLineGray);
        canvas_.drawArc(cx, base_y, 8, 7, 225, 315, kColLineGray);
        canvas_.fillCircle(cx, base_y, 2, kColMidGray);
        canvas_.drawLine(cx - 10, cy - 6, cx + 10, cy + 10, kColBlack);
        canvas_.drawLine(cx - 9, cy - 6, cx + 11, cy + 10, kColBlack);
        return;
    }

    canvas_.fillCircle(cx, base_y, 2, kColBlack);
    canvas_.drawArc(cx, base_y, 7, 5, 225, 315, bars >= 1 ? kColBlack : kColLineGray);
    canvas_.drawArc(cx, base_y, 12, 10, 225, 315, bars >= 2 ? kColBlack : kColLineGray);
    canvas_.drawArc(cx, base_y, 17, 15, 225, 315, bars >= 3 ? kColBlack : kColLineGray);
}

void PaperUi::draw_battery_icon(int x, int y, int pct, bool charging, bool usb) {
    const int bw = 34;
    const int bh = 18;
    // Outer body & positive terminal nub
    canvas_.drawRoundRect(x, y, bw, bh, 3, kColBlack);
    canvas_.drawRoundRect(x + 1, y + 1, bw - 2, bh - 2, 2, kColBlack);
    canvas_.fillRect(x + bw, y + 5, 3, bh - 10, kColBlack);

    int clamped = std::max(0, std::min(100, pct < 0 ? 0 : pct));
    int inner_w = bw - 6;
    int fill_w = (inner_w * clamped + 50) / 100;
    if (fill_w > 0) {
        uint32_t col = (clamped <= 15 && !charging && !usb) ? kColMidGray : kColBlack;
        canvas_.fillRect(x + 3, y + 3, fill_w, bh - 6, col);
    }

    // Lightning bolt indicator when charging or USB powered
    if (charging || usb) {
        int bx = x + bw / 2;
        int by = y + bh / 2;
        // White halo + black bolt so it stays visible over both black and white fills
        canvas_.fillTriangle(bx + 2, by - 7, bx - 4, by + 1, bx + 1, by + 1, kColWhite);
        canvas_.fillTriangle(bx - 2, by + 7, bx + 4, by - 1, bx - 1, by - 1, kColWhite);
        canvas_.drawLine(bx + 1, by - 6, bx - 3, by, kColBlack);
        canvas_.drawLine(bx - 3, by, bx + 2, by, kColBlack);
        canvas_.drawLine(bx + 2, by, bx - 2, by + 6, kColBlack);
    }
}

void PaperUi::draw_status_bar(const StatusInfo& status) {
    canvas_.fillRect(0, 0, kScreenW, kStatusBarH, kColWhite);
    canvas_.fillRect(0, kStatusBarH - 2, kScreenW, 2, kColBlack);

    // Left: [Y] Hacker News brand mark
    canvas_.fillRoundRect(14, 12, 30, 30, 4, kColBlack);
    canvas_.setFont(&fonts::FreeSansBold12pt7b);
    canvas_.setTextDatum(middle_center);
    canvas_.setTextColor(kColWhite, kColBlack);
    canvas_.drawString("Y", 29, 27);

    canvas_.setTextDatum(middle_left);
    canvas_.setTextColor(kColBlack, kColWhite);
    canvas_.drawString("Hacker News", 52, 27);

    // Right side (laid out right-to-left): Battery text + Battery icon + Wi-Fi text + Wi-Fi icon
    canvas_.setFont(&fonts::FreeSans9pt7b);
    canvas_.setTextDatum(middle_right);
    canvas_.setTextColor(kColBlack, kColWhite);

    char bat_buf[24];
    if (status.battery_pct >= 0 && status.battery_mv > 0) {
        snprintf(bat_buf, sizeof(bat_buf), "%d%% %.2fV", status.battery_pct, status.battery_mv / 1000.0f);
    } else if (status.battery_pct >= 0) {
        snprintf(bat_buf, sizeof(bat_buf), "%d%%", status.battery_pct);
    } else {
        snprintf(bat_buf, sizeof(bat_buf), "--%%");
    }
    int right_x = kScreenW - 14;
    canvas_.drawString(bat_buf, right_x, 27);
    int bat_text_w = canvas_.textWidth(bat_buf);

    int bat_icon_x = right_x - bat_text_w - 44;
    draw_battery_icon(bat_icon_x, 18, status.battery_pct, status.charging, status.usb_connected);

    // Subtle divider between Wi-Fi and Battery
    int sep_x = bat_icon_x - 10;
    canvas_.drawFastVLine(sep_x, 15, 24, kColLineGray);

    // Wi-Fi SSID / status + EspHub indicator dot
    std::string wifi_label;
    if (status.wifi_connected) {
        wifi_label = status.wifi_ssid.empty() ? "Wi-Fi" : status.wifi_ssid;
        if (wifi_label.size() > 9) {
            wifi_label.resize(8);
            wifi_label += ".";
        }
    } else {
        wifi_label = "Offline";
    }
    int wifi_text_right = sep_x - 10;
    canvas_.setTextColor(status.wifi_connected ? kColBlack : kColMidGray, kColWhite);
    canvas_.drawString(wifi_label.c_str(), wifi_text_right, 27);
    int wifi_text_w = canvas_.textWidth(wifi_label.c_str());

    int wifi_icon_cx = wifi_text_right - wifi_text_w - 18;
    draw_wifi_icon(wifi_icon_cx, 27, status.wifi_bars(), status.wifi_connected);

    // Tiny solid dot top-right of Wi-Fi icon when EspHub cloud is online
    if (status.esphub_connected) {
        canvas_.fillCircle(wifi_icon_cx + 12, 16, 3, kColBlack);
    }
}

void PaperUi::update_status_bar_only(const StatusInfo& status) {
    draw_status_bar(status);
    M5.Display.setEpdMode(epd_mode_t::epd_fastest);
    M5.Display.waitDisplay();
    M5.Display.setClipRect(0, 0, kScreenW, kStatusBarH);
    canvas_.pushSprite(0, 0);
    M5.Display.clearClipRect();
    M5.Display.display();
}

void PaperUi::draw_feed_tabs(HnFeed active_feed) {
    canvas_.fillRect(0, kSubBarY, kScreenW, kSubBarH, kColWhite);
    canvas_.drawFastHLine(0, kSubBarY + kSubBarH - 1, kScreenW, kColLineGray);

    const char* labels[4] = {"Top", "New", "Show", "Ask"};
    const int tab_w = 108;
    const int start_x = 12;

    canvas_.setFont(&fonts::FreeSansBold9pt7b);
    canvas_.setTextDatum(middle_center);

    for (int i = 0; i < 4; ++i) {
        int tx = start_x + i * tab_w;
        int ty = kSubBarY + 7;
        int tw = tab_w - 8;
        int th = kSubBarH - 14;
        bool active = (static_cast<int>(active_feed) == i);
        if (active) {
            canvas_.fillRoundRect(tx, ty, tw, th, 8, kColBlack);
            canvas_.setTextColor(kColWhite, kColBlack);
        } else {
            canvas_.drawRoundRect(tx, ty, tw, th, 8, kColLineGray);
            canvas_.setTextColor(kColDarkGray, kColWhite);
        }
        canvas_.drawString(labels[i], tx + tw / 2, ty + th / 2);
    }

    // Right-side Refresh button (x = 452..528)
    int rx = 452;
    int ry = kSubBarY + 7;
    int rw = 76;
    int rh = kSubBarH - 14;
    canvas_.drawRoundRect(rx, ry, rw, rh, 8, kColBlack);
    canvas_.setFont(&fonts::FreeSans9pt7b);
    canvas_.setTextColor(kColBlack, kColWhite);
    canvas_.drawString("Sync", rx + rw / 2, ry + rh / 2);
}

void PaperUi::draw_bottom_nav(int page_idx, int total_pages, const char* left_label, const char* center_hint, const char* right_label) {
    canvas_.fillRect(0, kNavBarY, kScreenW, kNavBarH, kColWhite);
    canvas_.fillRect(0, kNavBarY, kScreenW, 2, kColBlack);

    // Left button
    canvas_.drawRoundRect(14, kNavBarY + 10, 118, 42, 8, kColBlack);
    canvas_.setFont(&fonts::FreeSansBold9pt7b);
    canvas_.setTextDatum(middle_center);
    canvas_.setTextColor(kColBlack, kColWhite);
    canvas_.drawString(left_label, 14 + 59, kNavBarY + 31);

    // Right button
    canvas_.drawRoundRect(kScreenW - 132, kNavBarY + 10, 118, 42, 8, kColBlack);
    canvas_.drawString(right_label, kScreenW - 132 + 59, kNavBarY + 31);

    // Center page counter + gesture hint
    char pg[32];
    snprintf(pg, sizeof(pg), "Page %d / %d", page_idx + 1, std::max(1, total_pages));
    canvas_.setFont(&fonts::FreeSansBold9pt7b);
    canvas_.setTextColor(kColBlack, kColWhite);
    canvas_.drawString(pg, kScreenW / 2, kNavBarY + 22);

    canvas_.setFont(&fonts::Font0);
    canvas_.setTextColor(kColMidGray, kColWhite);
    canvas_.drawString(center_hint, kScreenW / 2, kNavBarY + 46);
}

void PaperUi::draw_overlay_card(const std::string& msg) {
    int cw = 440;
    int ch = 128;
    int cx = (kScreenW - cw) / 2;
    int cy = kContentY + (kContentH - ch) / 2;

    canvas_.fillRoundRect(cx + 4, cy + 4, cw, ch, 10, kColLineGray);
    canvas_.fillRoundRect(cx, cy, cw, ch, 10, kColWhite);
    canvas_.drawRoundRect(cx, cy, cw, ch, 10, kColBlack);
    canvas_.drawRoundRect(cx + 1, cy + 1, cw - 2, ch - 2, 9, kColBlack);

    canvas_.setFont(&fonts::FreeSansBold12pt7b);
    canvas_.setTextDatum(middle_center);
    canvas_.setTextColor(kColBlack, kColWhite);
    auto lines = wrap_text(msg, cw - 36, 3);
    int total_h = static_cast<int>(lines.size()) * 28;
    int start_y = cy + (ch - total_h) / 2 + 14;
    for (size_t i = 0; i < lines.size(); ++i) {
        canvas_.drawString(lines[i].c_str(), kScreenW / 2, start_y + static_cast<int>(i) * 28);
    }
}

std::vector<std::string> PaperUi::wrap_text(const std::string& text, int max_width, int max_lines) {
    std::vector<std::string> out;
    if (text.empty()) return out;

    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        std::string para = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? text.size() : nl + 1;

        if (para.empty()) {
            if (!out.empty() && !out.back().empty()) {
                out.push_back("");
                if (max_lines > 0 && static_cast<int>(out.size()) >= max_lines) return out;
            }
            continue;
        }

        std::string cur;
        size_t wpos = 0;
        while (wpos < para.size()) {
            while (wpos < para.size() && para[wpos] == ' ') ++wpos;
            if (wpos >= para.size()) break;
            size_t wend = para.find(' ', wpos);
            std::string word = (wend == std::string::npos) ? para.substr(wpos) : para.substr(wpos, wend - wpos);
            wpos = (wend == std::string::npos) ? para.size() : wend + 1;

            std::string candidate = cur.empty() ? word : (cur + " " + word);
            if (canvas_.textWidth(candidate.c_str()) <= max_width) {
                cur = std::move(candidate);
            } else {
                if (!cur.empty()) {
                    out.push_back(std::move(cur));
                    cur.clear();
                    if (max_lines > 0 && static_cast<int>(out.size()) >= max_lines) {
                        std::string& last = out.back();
                        while (last.size() > 3 && canvas_.textWidth((last + "...").c_str()) > max_width) {
                            last.pop_back();
                        }
                        last += "...";
                        return out;
                    }
                }
                // Break overly long token (e.g. URL) cleanly by character width
                if (canvas_.textWidth(word.c_str()) > max_width) {
                    std::string chunk;
                    for (char ch : word) {
                        std::string next_chunk = chunk + ch;
                        if (!chunk.empty() && canvas_.textWidth(next_chunk.c_str()) > max_width) {
                            out.push_back(std::move(chunk));
                            chunk.clear();
                            if (max_lines > 0 && static_cast<int>(out.size()) >= max_lines) {
                                std::string& last = out.back();
                                while (last.size() > 3 && canvas_.textWidth((last + "...").c_str()) > max_width) {
                                    last.pop_back();
                                }
                                last += "...";
                                return out;
                            }
                        }
                        chunk.push_back(ch);
                    }
                    cur = std::move(chunk);
                } else {
                    cur = std::move(word);
                }
            }
        }
        if (!cur.empty()) {
            out.push_back(std::move(cur));
            if (max_lines > 0 && static_cast<int>(out.size()) >= max_lines) {
                if (pos < text.size()) {
                    std::string& last = out.back();
                    while (last.size() > 3 && canvas_.textWidth((last + "...").c_str()) > max_width) {
                        last.pop_back();
                    }
                    last += "...";
                }
                return out;
            }
        }
    }
    return out;
}

void PaperUi::render_list(const StatusInfo& status,
                          HnFeed active_feed,
                          const std::vector<HnStory>& stories,
                          int page_idx,
                          const std::string& overlay_msg,
                          bool full_refresh) {
    canvas_.fillSprite(kColWhite);
    draw_status_bar(status);
    draw_feed_tabs(active_feed);

    int total_pages = std::max(1, static_cast<int>((stories.size() + kStoriesPerPage - 1) / kStoriesPerPage));
    int safe_page = std::max(0, std::min(page_idx, total_pages - 1));

    if (!stories.empty()) {
        int start = safe_page * kStoriesPerPage;
        for (int i = 0; i < kStoriesPerPage; ++i) {
            int idx = start + i;
            if (idx >= static_cast<int>(stories.size())) break;

            const HnStory& st = stories[idx];
            int y0 = kContentY + i * kStoryCardH;

            // Rank pill (left gutter)
            canvas_.fillRoundRect(14, y0 + 14, 38, 28, 6, kColLightGray);
            canvas_.setFont(&fonts::FreeSansBold9pt7b);
            canvas_.setTextDatum(middle_center);
            canvas_.setTextColor(kColBlack, kColLightGray);
            char rbuf[16];
            snprintf(rbuf, sizeof(rbuf), "%02d", idx + 1);
            canvas_.drawString(rbuf, 33, y0 + 28);

            // Title (up to 3 lines, crisp FreeSansBold12pt7b)
            canvas_.setFont(&fonts::FreeSansBold12pt7b);
            canvas_.setTextDatum(top_left);
            canvas_.setTextColor(kColBlack, kColWhite);
            auto title_lines = wrap_text(st.title, kScreenW - 76, 3);
            for (size_t l = 0; l < title_lines.size(); ++l) {
                canvas_.drawString(title_lines[l].c_str(), 62, y0 + 11 + static_cast<int>(l) * 26);
            }

            // Bottom metadata row: points, comments, author, age + domain on right
            int meta_y = y0 + kStoryCardH - 26;
            canvas_.setFont(&fonts::FreeSans9pt7b);
            canvas_.setTextDatum(top_left);
            canvas_.setTextColor(kColDarkGray, kColWhite);

            std::string age = hn_format_age(st.created_at_i, status.server_epoch);
            char meta_buf[128];
            if (!age.empty()) {
                snprintf(meta_buf, sizeof(meta_buf), "^ %d pts  |  %d cmts  |  %s  |  %s",
                         st.points, st.num_comments, st.author.c_str(), age.c_str());
            } else {
                snprintf(meta_buf, sizeof(meta_buf), "^ %d pts  |  %d cmts  |  %s",
                         st.points, st.num_comments, st.author.c_str());
            }

            // Right-aligned domain chip (truncate if needed)
            std::string dom = st.domain;
            if (dom.size() > 20) {
                dom.resize(19);
                dom += ".";
            }
            int dom_w = canvas_.textWidth(dom.c_str());
            int max_meta_w = kScreenW - 62 - dom_w - 26;
            std::string meta_str(meta_buf);
            while (meta_str.size() > 4 && canvas_.textWidth(meta_str.c_str()) > max_meta_w) {
                meta_str.pop_back();
            }
            canvas_.drawString(meta_str.c_str(), 62, meta_y);

            canvas_.setTextDatum(top_right);
            canvas_.setTextColor(kColMidGray, kColWhite);
            canvas_.drawString(dom.c_str(), kScreenW - 14, meta_y);

            // Card divider
            if (i < kStoriesPerPage - 1) {
                canvas_.drawFastHLine(14, y0 + kStoryCardH - 1, kScreenW - 28, kColLineGray);
            }
        }
    }

    if (!overlay_msg.empty()) {
        draw_overlay_card(overlay_msg);
    }

    draw_bottom_nav(safe_page, total_pages, "< Prev", "Swipe L/R: Page  |  Down: Sync  |  Tap: Read", "Next >");
    push_full(full_refresh);
}

void PaperUi::build_detail_layout(const HnStory& story,
                                  const std::vector<HnComment>& comments,
                                  bool comments_loading,
                                  const std::string& comments_err,
                                  int64_t server_epoch) {
    detail_lines_.clear();
    detail_pages_.clear();

    const int text_w = kScreenW - 32;

    // Story Title
    canvas_.setFont(&fonts::FreeSansBold12pt7b);
    for (const auto& l : wrap_text(story.title, text_w)) {
        detail_lines_.push_back({DetailLineKind::TITLE, l, 28});
    }
    detail_lines_.push_back({DetailLineKind::SPACER, "", 6});

    // Story Meta
    std::string age = hn_format_age(story.created_at_i, server_epoch);
    char meta[128];
    if (!age.empty()) {
        snprintf(meta, sizeof(meta), "^ %d points  |  by %s  |  %d comments  |  %s ago",
                 story.points, story.author.c_str(), story.num_comments, age.c_str());
    } else {
        snprintf(meta, sizeof(meta), "^ %d points  |  by %s  |  %d comments",
                 story.points, story.author.c_str(), story.num_comments);
    }
    canvas_.setFont(&fonts::FreeSans9pt7b);
    for (const auto& l : wrap_text(meta, text_w)) {
        detail_lines_.push_back({DetailLineKind::META, l, 22});
    }

    if (!story.url.empty()) {
        for (const auto& l : wrap_text(story.url, text_w, 2)) {
            detail_lines_.push_back({DetailLineKind::URL, l, 22});
        }
    }

    detail_lines_.push_back({DetailLineKind::DIVIDER, "", 14});

    // Optional Story Text (Ask HN / Show HN / text post)
    if (!story.story_text.empty()) {
        canvas_.setFont(&fonts::FreeSans9pt7b);
        for (const auto& l : wrap_text(story.story_text, text_w)) {
            detail_lines_.push_back({DetailLineKind::BODY, l, l.empty() ? 10 : 23});
        }
        detail_lines_.push_back({DetailLineKind::DIVIDER, "", 14});
    }

    // Comments Section
    if (comments_loading) {
        detail_lines_.push_back({DetailLineKind::META, "Loading top comments...", 26});
    } else if (!comments_err.empty()) {
        detail_lines_.push_back({DetailLineKind::META, "Could not load comments: " + comments_err, 26});
    } else if (comments.empty()) {
        detail_lines_.push_back({DetailLineKind::META, "No comments yet.", 26});
    } else {
        char hdr[64];
        snprintf(hdr, sizeof(hdr), "TOP COMMENTS (%u)", static_cast<unsigned>(comments.size()));
        detail_lines_.push_back({DetailLineKind::META, hdr, 26});
        detail_lines_.push_back({DetailLineKind::SPACER, "", 4});

        for (size_t c = 0; c < comments.size(); ++c) {
            const HnComment& cm = comments[c];
            std::string cage = hn_format_age(cm.created_at_i, server_epoch);
            char chdr[96];
            if (!cage.empty()) {
                snprintf(chdr, sizeof(chdr), "#%u  %s  (%s ago)",
                         static_cast<unsigned>(c + 1), cm.author.c_str(), cage.c_str());
            } else {
                snprintf(chdr, sizeof(chdr), "#%u  %s",
                         static_cast<unsigned>(c + 1), cm.author.c_str());
            }
            detail_lines_.push_back({DetailLineKind::COMMENT_HEADER, chdr, 30});

            canvas_.setFont(&fonts::FreeSans9pt7b);
            for (const auto& l : wrap_text(cm.text, text_w - 8)) {
                detail_lines_.push_back({DetailLineKind::COMMENT_BODY, l, l.empty() ? 10 : 23});
            }
            detail_lines_.push_back({DetailLineKind::SPACER, "", 12});
        }
    }

    // Paginate cleanly into kContentH - 20 px pages
    const int max_page_h = kContentH - 20;
    size_t idx = 0;
    while (idx < detail_lines_.size()) {
        int y = 0;
        size_t start = idx;
        while (idx < detail_lines_.size()) {
            int h = detail_lines_[idx].height;
            if (idx > start && y + h > max_page_h) {
                break;
            }
            // Avoid orphan comment header at bottom of a page
            if (detail_lines_[idx].kind == DetailLineKind::COMMENT_HEADER &&
                idx > start && y + h + 28 > max_page_h) {
                break;
            }
            y += h;
            ++idx;
        }
        detail_pages_.push_back({start, idx});
    }
    if (detail_pages_.empty()) {
        detail_pages_.push_back({0, 0});
    }
}

void PaperUi::render_detail(const StatusInfo& status,
                            const HnStory& story,
                            int page_idx,
                            bool full_refresh) {
    canvas_.fillSprite(kColWhite);
    draw_status_bar(status);

    // Detail Sub-bar (y = 54..102)
    canvas_.fillRect(0, kSubBarY, kScreenW, kSubBarH, kColWhite);
    canvas_.drawFastHLine(0, kSubBarY + kSubBarH - 1, kScreenW, kColLineGray);

    // < Back button
    canvas_.fillRoundRect(14, kSubBarY + 7, 108, kSubBarH - 14, 8, kColBlack);
    canvas_.setFont(&fonts::FreeSansBold9pt7b);
    canvas_.setTextDatum(middle_center);
    canvas_.setTextColor(kColWhite, kColBlack);
    canvas_.drawString("< Back", 14 + 54, kSubBarY + kSubBarH / 2);

    // Domain in sub-bar
    std::string dom = story.domain;
    if (dom.size() > 28) {
        dom.resize(27);
        dom += ".";
    }
    canvas_.setFont(&fonts::FreeSans9pt7b);
    canvas_.setTextDatum(middle_right);
    canvas_.setTextColor(kColDarkGray, kColWhite);
    canvas_.drawString(dom.c_str(), kScreenW - 14, kSubBarY + kSubBarH / 2);

    int total_pages = detail_page_count();
    int safe_page = std::max(0, std::min(page_idx, total_pages - 1));
    const DetailPage& pg = detail_pages_[safe_page];

    int y = kContentY + 12;
    for (size_t i = pg.start_idx; i < pg.end_idx && i < detail_lines_.size(); ++i) {
        const DetailLine& dl = detail_lines_[i];
        switch (dl.kind) {
            case DetailLineKind::TITLE:
                canvas_.setFont(&fonts::FreeSansBold12pt7b);
                canvas_.setTextDatum(top_left);
                canvas_.setTextColor(kColBlack, kColWhite);
                canvas_.drawString(dl.text.c_str(), 16, y);
                break;
            case DetailLineKind::META:
                canvas_.setFont(&fonts::FreeSansBold9pt7b);
                canvas_.setTextDatum(top_left);
                canvas_.setTextColor(kColDarkGray, kColWhite);
                canvas_.drawString(dl.text.c_str(), 16, y);
                break;
            case DetailLineKind::URL:
                canvas_.setFont(&fonts::FreeSans9pt7b);
                canvas_.setTextDatum(top_left);
                canvas_.setTextColor(kColMidGray, kColWhite);
                canvas_.drawString(dl.text.c_str(), 16, y);
                break;
            case DetailLineKind::BODY:
                if (!dl.text.empty()) {
                    canvas_.setFont(&fonts::FreeSans9pt7b);
                    canvas_.setTextDatum(top_left);
                    canvas_.setTextColor(kColBlack, kColWhite);
                    canvas_.drawString(dl.text.c_str(), 16, y);
                }
                break;
            case DetailLineKind::COMMENT_HEADER:
                // Light gray header strip inspired by official M5PaperS3-UserDemo
                canvas_.fillRect(14, y + 2, kScreenW - 28, 24, kColLightGray);
                canvas_.fillRect(14, y + 2, 4, 24, kColBlack);
                canvas_.setFont(&fonts::FreeSansBold9pt7b);
                canvas_.setTextDatum(middle_left);
                canvas_.setTextColor(kColBlack, kColLightGray);
                canvas_.drawString(dl.text.c_str(), 24, y + 14);
                break;
            case DetailLineKind::COMMENT_BODY:
                if (!dl.text.empty()) {
                    canvas_.setFont(&fonts::FreeSans9pt7b);
                    canvas_.setTextDatum(top_left);
                    canvas_.setTextColor(kColBlack, kColWhite);
                    canvas_.drawString(dl.text.c_str(), 20, y);
                }
                break;
            case DetailLineKind::DIVIDER:
                canvas_.drawFastHLine(16, y + dl.height / 2, kScreenW - 32, kColLineGray);
                break;
            case DetailLineKind::SPACER:
                break;
        }
        y += dl.height;
    }

    const char* left_btn = (safe_page == 0) ? "< Back" : "< Prev";
    draw_bottom_nav(safe_page, total_pages, left_btn, "Swipe L/R or U/D: Turn Page  |  Right on Pg1: Back", "Next >");
    push_full(full_refresh);
}
