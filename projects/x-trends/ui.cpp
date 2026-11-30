#include "ui.h"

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
    int base_y = cy + 8;
    if (!connected) {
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

    if (charging || usb) {
        int bx = x + bw / 2;
        int by = y + bh / 2;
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

    // Left: [X] X Trends brand mark
    canvas_.fillRoundRect(14, 12, 30, 30, 5, kColBlack);
    canvas_.setFont(&fonts::FreeSansBold12pt7b);
    canvas_.setTextDatum(middle_center);
    canvas_.setTextColor(kColWhite, kColBlack);
    canvas_.drawString("X", 29, 27);

    canvas_.setTextDatum(middle_left);
    canvas_.setTextColor(kColBlack, kColWhite);
    canvas_.drawString("X Trends", 52, 27);

    // Right: Battery + Wi-Fi
    canvas_.setFont(&fonts::FreeSans9pt7b);
    canvas_.setTextDatum(middle_right);
    canvas_.setTextColor(kColBlack, kColWhite);

    char bat_buf[48];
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

    int sep_x = bat_icon_x - 10;
    canvas_.drawFastVLine(sep_x, 15, 24, kColLineGray);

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

void PaperUi::draw_region_tabs(TrendRegion active_region) {
    canvas_.fillRect(0, kSubBarY, kScreenW, kSubBarH, kColWhite);
    canvas_.drawFastHLine(0, kSubBarY + kSubBarH - 1, kScreenW, kColLineGray);

    const int tab_w = 108;
    const int start_x = 12;

    canvas_.setFont(&fonts::FreeSansBold9pt7b);
    canvas_.setTextDatum(middle_center);

    for (int i = 0; i < 4; ++i) {
        int tx = start_x + i * tab_w;
        int ty = kSubBarY + 7;
        int tw = tab_w - 8;
        int th = kSubBarH - 14;
        bool active = (static_cast<int>(active_region) == i);
        if (active) {
            canvas_.fillRoundRect(tx, ty, tw, th, 8, kColBlack);
            canvas_.setTextColor(kColWhite, kColBlack);
        } else {
            canvas_.drawRoundRect(tx, ty, tw, th, 8, kColLineGray);
            canvas_.setTextColor(kColDarkGray, kColWhite);
        }
        canvas_.drawString(region_tab_label(static_cast<TrendRegion>(i)), tx + tw / 2, ty + th / 2);
    }

    int rx = 452;
    int ry = kSubBarY + 7;
    int rw = 76;
    int rh = kSubBarH - 14;
    canvas_.drawRoundRect(rx, ry, rw, rh, 8, kColBlack);
    canvas_.setFont(&fonts::FreeSans9pt7b);
    canvas_.setTextColor(kColBlack, kColWhite);
    canvas_.drawString("Sync", rx + rw / 2, ry + rh / 2);
}

void PaperUi::draw_sparkline(int x, int y, int w, int h, const std::vector<SparkPoint>& pts) {
    canvas_.fillRoundRect(x, y, w, h, 6, kColWhite);
    canvas_.drawRoundRect(x, y, w, h, 6, kColLineGray);

    int pad_x = 8;
    int pad_y = 8;
    int pw = w - pad_x * 2;
    int ph = h - pad_y * 2;

    // Subtle horizontal rank guide lines (#1, #25, #50)
    canvas_.drawFastHLine(x + pad_x, y + pad_y, pw, kColLightGray);
    canvas_.drawFastHLine(x + pad_x, y + pad_y + ph / 2, pw, kColLightGray);
    canvas_.drawFastHLine(x + pad_x, y + pad_y + ph, pw, kColLightGray);

    if (pts.empty()) {
        canvas_.setFont(&fonts::Font0);
        canvas_.setTextDatum(middle_center);
        canvas_.setTextColor(kColMidGray, kColWhite);
        canvas_.drawString("8h trend", x + w / 2, y + h / 2);
        return;
    }

    auto map_x = [&](int sx) { return x + pad_x + (sx * pw) / 140; };
    auto map_y = [&](int sy) { return y + pad_y + (sy * ph) / 50; };

    for (size_t i = 1; i < pts.size(); ++i) {
        int x0 = map_x(pts[i - 1].x);
        int y0 = map_y(pts[i - 1].y);
        int x1 = map_x(pts[i].x);
        int y1 = map_y(pts[i].y);
        canvas_.drawLine(x0, y0, x1, y1, kColBlack);
        canvas_.drawLine(x0, y0 + 1, x1, y1 + 1, kColBlack);
    }

    // Highlight latest "Now" point
    int lx = map_x(pts.back().x);
    int ly = map_y(pts.back().y);
    canvas_.fillCircle(lx, ly, 3, kColBlack);
}

void PaperUi::draw_large_chart(int x, int y, int w, int h, const XTrend& trend) {
    canvas_.fillRoundRect(x, y, w, h, 10, kColWhite);
    canvas_.drawRoundRect(x, y, w, h, 10, kColBlack);

    // Chart title
    canvas_.setFont(&fonts::FreeSansBold9pt7b);
    canvas_.setTextDatum(top_left);
    canvas_.setTextColor(kColBlack, kColWhite);
    canvas_.drawString("8-Hour Rank Trajectory", x + 14, y + 10);

    canvas_.setFont(&fonts::Font0);
    canvas_.setTextDatum(top_right);
    canvas_.setTextColor(kColMidGray, kColWhite);
    canvas_.drawString("Higher = Closer to #1", x + w - 14, y + 14);

    int gx = x + 46;
    int gy = y + 36;
    int gw = w - 62;
    int gh = h - 66;

    // Horizontal gridlines & Y-axis labels (#1, #15, #30, #50)
    const int ranks[4] = {1, 15, 30, 50};
    canvas_.setFont(&fonts::Font0);
    canvas_.setTextDatum(middle_right);
    canvas_.setTextColor(kColMidGray, kColWhite);
    for (int r : ranks) {
        int ry = gy + ((r - 1) * gh) / 49;
        canvas_.drawFastHLine(gx, ry, gw, kColLightGray);
        char lbl[16];
        snprintf(lbl, sizeof(lbl), "#%d", r);
        canvas_.drawString(lbl, gx - 6, ry);
    }

    // X-axis labels (-7h, -5h, -3h, -1h, Now)
    const int xvals[5] = {0, 35, 70, 105, 140};
    const char* xlbls[5] = {"-7h", "-5h", "-3h", "-1h", "Now"};
    canvas_.setTextDatum(top_center);
    for (int i = 0; i < 5; ++i) {
        int tx = gx + (xvals[i] * gw) / 140;
        canvas_.drawFastVLine(tx, gy, gh, kColLightGray);
        canvas_.drawString(xlbls[i], tx, gy + gh + 6);
    }

    // Plot area border
    canvas_.drawRect(gx, gy, gw, gh, kColMidGray);

    if (trend.points.empty()) {
        canvas_.setFont(&fonts::FreeSans9pt7b);
        canvas_.setTextDatum(middle_center);
        canvas_.setTextColor(kColMidGray, kColWhite);
        canvas_.drawString("No 8-hour history available yet", gx + gw / 2, gy + gh / 2);
        return;
    }

    auto map_x = [&](int sx) { return gx + (sx * gw) / 140; };
    auto map_y = [&](int sy) { return gy + (sy * gh) / 50; };

    // Light gray shaded fill under trajectory
    int base_y = gy + gh;
    for (size_t i = 1; i < trend.points.size(); ++i) {
        int x0 = map_x(trend.points[i - 1].x);
        int y0 = map_y(trend.points[i - 1].y);
        int x1 = map_x(trend.points[i].x);
        int y1 = map_y(trend.points[i].y);
        canvas_.fillTriangle(x0, y0, x1, y1, x0, base_y, kColLightGray);
        canvas_.fillTriangle(x1, y1, x1, base_y, x0, base_y, kColLightGray);
    }

    // Re-draw horizontal guide lines faintly over shaded area for readability
    for (int r : ranks) {
        int ry = gy + ((r - 1) * gh) / 49;
        canvas_.drawFastHLine(gx + 1, ry, gw - 2, kColLineGray);
    }

    // Crisp thick curve (3px) + ringed data points
    for (size_t i = 1; i < trend.points.size(); ++i) {
        int x0 = map_x(trend.points[i - 1].x);
        int y0 = map_y(trend.points[i - 1].y);
        int x1 = map_x(trend.points[i].x);
        int y1 = map_y(trend.points[i].y);
        canvas_.drawLine(x0, y0 - 1, x1, y1 - 1, kColBlack);
        canvas_.drawLine(x0, y0, x1, y1, kColBlack);
        canvas_.drawLine(x0, y0 + 1, x1, y1 + 1, kColBlack);
    }

    for (size_t i = 0; i < trend.points.size(); ++i) {
        int px = map_x(trend.points[i].x);
        int py = map_y(trend.points[i].y);
        bool is_last = (i + 1 == trend.points.size());
        canvas_.fillCircle(px, py, is_last ? 6 : 4, kColWhite);
        canvas_.drawCircle(px, py, is_last ? 6 : 4, kColBlack);
        canvas_.fillCircle(px, py, is_last ? 3 : 2, kColBlack);
    }
}

void PaperUi::draw_bottom_nav(int cur_idx, int total_count, const char* counter_prefix,
                              const char* left_label, const char* center_hint, const char* right_label) {
    canvas_.fillRect(0, kNavBarY, kScreenW, kNavBarH, kColWhite);
    canvas_.fillRect(0, kNavBarY, kScreenW, 2, kColBlack);

    canvas_.drawRoundRect(14, kNavBarY + 10, 118, 42, 8, kColBlack);
    canvas_.setFont(&fonts::FreeSansBold9pt7b);
    canvas_.setTextDatum(middle_center);
    canvas_.setTextColor(kColBlack, kColWhite);
    canvas_.drawString(left_label, 14 + 59, kNavBarY + 31);

    canvas_.drawRoundRect(kScreenW - 132, kNavBarY + 10, 118, 42, 8, kColBlack);
    canvas_.drawString(right_label, kScreenW - 132 + 59, kNavBarY + 31);

    char pg[48];
    snprintf(pg, sizeof(pg), "%s %d / %d", counter_prefix, cur_idx + 1, std::max(1, total_count));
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

        if (para.empty()) continue;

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
                return out;
            }
        }
    }
    return out;
}

void PaperUi::render_list(const StatusInfo& status,
                          TrendRegion active_region,
                          const std::vector<XTrend>& trends,
                          int page_idx,
                          const std::string& overlay_msg,
                          bool full_refresh) {
    canvas_.fillSprite(kColWhite);
    draw_status_bar(status);
    draw_region_tabs(active_region);

    int total_pages = std::max(1, static_cast<int>((trends.size() + kTrendsPerPage - 1) / kTrendsPerPage));
    int safe_page = std::max(0, std::min(page_idx, total_pages - 1));

    if (!trends.empty()) {
        int start = safe_page * kTrendsPerPage;
        for (int i = 0; i < kTrendsPerPage; ++i) {
            int idx = start + i;
            if (idx >= static_cast<int>(trends.size())) break;

            const XTrend& tr = trends[idx];
            int y0 = kContentY + i * kTrendCardH;

            // Left rank pill (#1..#3 inverted black for top-3 visual hierarchy)
            bool top3 = (tr.rank >= 1 && tr.rank <= 3);
            canvas_.fillRoundRect(14, y0 + 18, 44, 30, 6, top3 ? kColBlack : kColLightGray);
            canvas_.setFont(&fonts::FreeSansBold9pt7b);
            canvas_.setTextDatum(middle_center);
            canvas_.setTextColor(top3 ? kColWhite : kColBlack, top3 ? kColBlack : kColLightGray);
            char rbuf[16];
            snprintf(rbuf, sizeof(rbuf), "#%02d", tr.rank);
            canvas_.drawString(rbuf, 36, y0 + 33);

            // Right sparkline box (x = 408..526, w = 118, h = 58)
            draw_sparkline(408, y0 + 36, 118, 58, tr.points);

            // Topic name (up to 2 crisp wrapped lines, left of sparkline)
            canvas_.setFont(&fonts::FreeSansBold12pt7b);
            canvas_.setTextDatum(top_left);
            canvas_.setTextColor(kColBlack, kColWhite);
            auto lines = wrap_text(tr.name, 330, 2);
            for (size_t l = 0; l < lines.size(); ++l) {
                canvas_.drawString(lines[l].c_str(), 68, y0 + 18 + static_cast<int>(l) * 28);
            }

            // Bottom row: Volume + Momentum pill
            int meta_y = y0 + kTrendCardH - 36;
            const char* mlabel = momentum_label(tr.momentum);
            bool hot = (tr.momentum == TrendMomentum::RISING || tr.momentum == TrendMomentum::NEW_ENTRY);
            int pill_w = 56;
            if (hot) {
                canvas_.fillRoundRect(68, meta_y, pill_w, 22, 5, kColBlack);
                canvas_.setFont(&fonts::Font0);
                canvas_.setTextDatum(middle_center);
                canvas_.setTextColor(kColWhite, kColBlack);
                canvas_.drawString(mlabel, 68 + pill_w / 2, meta_y + 11);
            } else {
                canvas_.drawRoundRect(68, meta_y, pill_w, 22, 5, kColMidGray);
                canvas_.setFont(&fonts::Font0);
                canvas_.setTextDatum(middle_center);
                canvas_.setTextColor(kColDarkGray, kColWhite);
                canvas_.drawString(mlabel, 68 + pill_w / 2, meta_y + 11);
            }

            canvas_.setFont(&fonts::FreeSans9pt7b);
            canvas_.setTextDatum(middle_left);
            canvas_.setTextColor(kColDarkGray, kColWhite);
            canvas_.drawString(tr.volume.c_str(), 68 + pill_w + 10, meta_y + 11);

            if (i < kTrendsPerPage - 1) {
                canvas_.drawFastHLine(14, y0 + kTrendCardH - 1, kScreenW - 28, kColLineGray);
            }
        }
    }

    if (!overlay_msg.empty()) {
        draw_overlay_card(overlay_msg);
    }

    std::string hint = "Swipe L/R: Page  |  Down: Sync  |  Tap: Details";
    if (!status.updated_utc.empty()) {
        hint = "Updated " + status.updated_utc + "  |  Tap trend for chart & QR";
    }
    draw_bottom_nav(safe_page, total_pages, "Page", "< Prev", hint.c_str(), "Next >");
    push_full(full_refresh);
}

void PaperUi::render_detail(const StatusInfo& status,
                            TrendRegion active_region,
                            const XTrend& trend,
                            int trend_idx,
                            int total_trends,
                            bool full_refresh) {
    canvas_.fillSprite(kColWhite);
    draw_status_bar(status);

    // Detail Sub-bar (y = 54..102)
    canvas_.fillRect(0, kSubBarY, kScreenW, kSubBarH, kColWhite);
    canvas_.drawFastHLine(0, kSubBarY + kSubBarH - 1, kScreenW, kColLineGray);

    canvas_.fillRoundRect(14, kSubBarY + 7, 108, kSubBarH - 14, 8, kColBlack);
    canvas_.setFont(&fonts::FreeSansBold9pt7b);
    canvas_.setTextDatum(middle_center);
    canvas_.setTextColor(kColWhite, kColBlack);
    canvas_.drawString("< Back", 14 + 54, kSubBarY + kSubBarH / 2);

    canvas_.setFont(&fonts::FreeSans9pt7b);
    canvas_.setTextDatum(middle_center);
    canvas_.setTextColor(kColDarkGray, kColWhite);
    canvas_.drawString(region_full_name(active_region), kScreenW / 2, kSubBarY + kSubBarH / 2);

    char rk[24];
    snprintf(rk, sizeof(rk), "Rank #%d", trend.rank);
    canvas_.setFont(&fonts::FreeSansBold9pt7b);
    canvas_.setTextDatum(middle_right);
    canvas_.setTextColor(kColBlack, kColWhite);
    canvas_.drawString(rk, kScreenW - 14, kSubBarY + kSubBarH / 2);

    // Hero Topic Card (y = 118..296)
    int hy = kContentY + 16;
    canvas_.fillRoundRect(16, hy, kScreenW - 32, 168, 10, kColLightGray);
    canvas_.drawRoundRect(16, hy, kScreenW - 32, 168, 10, kColBlack);

    // Top row inside hero card: Rank + Momentum pill + Updated UTC
    canvas_.fillRoundRect(30, hy + 16, 68, 28, 6, kColBlack);
    canvas_.setFont(&fonts::FreeSansBold9pt7b);
    canvas_.setTextDatum(middle_center);
    canvas_.setTextColor(kColWhite, kColBlack);
    char rbadge[16];
    snprintf(rbadge, sizeof(rbadge), "#%02d", trend.rank);
    canvas_.drawString(rbadge, 64, hy + 30);

    canvas_.fillRoundRect(108, hy + 16, 72, 28, 6, kColWhite);
    canvas_.drawRoundRect(108, hy + 16, 72, 28, 6, kColBlack);
    canvas_.setTextColor(kColBlack, kColWhite);
    canvas_.drawString(momentum_label(trend.momentum), 144, hy + 30);

    if (!status.updated_utc.empty()) {
        canvas_.setFont(&fonts::FreeSans9pt7b);
        canvas_.setTextDatum(middle_right);
        canvas_.setTextColor(kColDarkGray, kColLightGray);
        canvas_.drawString(status.updated_utc.c_str(), kScreenW - 30, hy + 30);
    }

    // Topic Title (large bold)
    canvas_.setFont(&fonts::FreeSansBold18pt7b);
    canvas_.setTextDatum(top_left);
    canvas_.setTextColor(kColBlack, kColLightGray);
    auto title_lines = wrap_text(trend.name, kScreenW - 64, 2);
    for (size_t i = 0; i < title_lines.size(); ++i) {
        canvas_.drawString(title_lines[i].c_str(), 30, hy + 56 + static_cast<int>(i) * 38);
    }

    // Volume line at bottom of hero card
    canvas_.setFont(&fonts::FreeSansBold9pt7b);
    canvas_.setTextDatum(bottom_left);
    canvas_.setTextColor(kColDarkGray, kColLightGray);
    std::string vline = "Volume: " + trend.volume + "   |   Region: " + region_full_name(active_region);
    canvas_.drawString(vline.c_str(), 30, hy + 154);

    // Large 8-Hour Rank History Chart (y = 304..544)
    draw_large_chart(16, hy + 186, kScreenW - 32, 240, trend);

    // Scannable QR Code Card (y = 562..878)
    int qy = hy + 444;
    int qh = kNavBarY - qy - 16;
    canvas_.fillRoundRect(16, qy, kScreenW - 32, qh, 10, kColWhite);
    canvas_.drawRoundRect(16, qy, kScreenW - 32, qh, 10, kColBlack);

    // Pick QR version cleanly based on URL length
    uint8_t qr_ver = 4;
    if (trend.x_url.size() > 60) qr_ver = 6;
    if (trend.x_url.size() > 100) qr_ver = 8;

    int qr_size = std::min(196, qh - 32);
    int qr_x = 34;
    int qr_y = qy + (qh - qr_size) / 2;
    canvas_.qrcode(trend.x_url.c_str(), qr_x, qr_y, qr_size, qr_ver, false);

    // Instructions & URL next to QR
    int tx = qr_x + qr_size + 22;
    int tw = kScreenW - 30 - tx;
    canvas_.setFont(&fonts::FreeSansBold12pt7b);
    canvas_.setTextDatum(top_left);
    canvas_.setTextColor(kColBlack, kColWhite);
    canvas_.drawString("Open on X", tx, qr_y + 10);

    canvas_.setFont(&fonts::FreeSans9pt7b);
    canvas_.setTextColor(kColDarkGray, kColWhite);
    auto desc_lines = wrap_text("Scan the QR code with your phone to browse live posts for this trend.", tw, 4);
    for (size_t i = 0; i < desc_lines.size(); ++i) {
        canvas_.drawString(desc_lines[i].c_str(), tx, qr_y + 44 + static_cast<int>(i) * 23);
    }

    canvas_.setFont(&fonts::Font0);
    canvas_.setTextColor(kColMidGray, kColWhite);
    auto url_lines = wrap_text(trend.x_url, tw, 3);
    for (size_t i = 0; i < url_lines.size(); ++i) {
        canvas_.drawString(url_lines[i].c_str(), tx, qr_y + qr_size - 38 + static_cast<int>(i) * 12);
    }

    const char* left_btn = (trend_idx == 0) ? "< Back" : "< Prev";
    draw_bottom_nav(trend_idx, total_trends, "Trend", left_btn,
                    "Swipe L/R: Prev/Next Trend  |  Down: Back", "Next >");
    push_full(full_refresh);
}
