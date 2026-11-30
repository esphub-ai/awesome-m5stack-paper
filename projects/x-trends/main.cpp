#include <M5Unified.hpp>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "driver/gpio.h"
#include "eh_agent.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "trends_api.h"
#include "trends_types.h"
#include "ui.h"

static const char* TAG = "x_trends";

// Official M5PaperS3-UserDemo USB detect pin (GPIO5: 1 = USB connected)
static constexpr gpio_num_t kPinUsbDet = GPIO_NUM_5;
// Auto-refresh interval for desk e-ink dashboard (10 minutes)
static constexpr int64_t kAutoRefreshMs = 10LL * 60LL * 1000LL;

namespace {

enum class ViewMode {
    LIST,
    DETAIL,
};

struct FetchJob {
    TrendRegion region;
    uint32_t seq;
    bool silent;
};

struct AppState {
    std::mutex mu;
    ViewMode view = ViewMode::LIST;
    TrendRegion region = TrendRegion::GLOBAL;
    int list_page = 0;
    int selected_idx = -1;

    std::vector<XTrend> trends;
    std::string updated_utc;
    bool loading = false;
    std::string err;

    uint32_t active_seq = 0;
    int64_t last_fetch_ms = 0;

    bool needs_redraw = true;
    bool needs_full_refresh = true;
};

AppState g_app;
PaperUi g_ui;
QueueHandle_t g_fetch_queue = nullptr;

int64_t millis_now() {
    return esp_timer_get_time() / 1000LL;
}

// Live Wi-Fi (SDK-managed via eh_agent) + PaperS3 power/battery status
// Referencing M5Unified Power_Class (GPIO3 ADC1 + GPIO4 CHG_STAT) & M5PaperS3-UserDemo (GPIO5 USB_DET)
StatusInfo sample_status(const std::string& updated_utc) {
    StatusInfo st;
    st.updated_utc = updated_utc;
    st.esphub_connected = eh_connected();

    wifi_ap_record_t ap = {};
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        esp_netif_ip_info_t ip = {};
        if (netif && esp_netif_get_ip_info(netif, &ip) == ESP_OK && ip.ip.addr != 0) {
            st.wifi_connected = true;
            st.wifi_ssid = reinterpret_cast<const char*>(ap.ssid);
            st.wifi_rssi = ap.rssi;
        }
    }

    st.battery_mv = M5.Power.getBatteryVoltage();
    st.battery_pct = M5.Power.getBatteryLevel();
    if (st.battery_pct < 0 && st.battery_mv > 0) {
        int pct = (st.battery_mv - 3300) * 100 / (4200 - 3300);
        st.battery_pct = std::max(0, std::min(100, pct));
    }
    st.charging = (M5.Power.isCharging() == m5::Power_Class::is_charging_t::is_charging);
    st.usb_connected = (gpio_get_level(kPinUsbDet) == 1);
    return st;
}

void enqueue_fetch(TrendRegion region, bool full_refresh, bool silent = false) {
    FetchJob job = {};
    job.region = region;
    job.silent = silent;
    {
        std::lock_guard<std::mutex> lk(g_app.mu);
        bool region_changed = (g_app.region != region);
        g_app.region = region;
        if (!silent || region_changed) {
            g_app.view = ViewMode::LIST;
            g_app.list_page = 0;
            g_app.loading = true;
            g_app.err.clear();
            g_app.needs_redraw = true;
            if (full_refresh) g_app.needs_full_refresh = true;
        }
        g_app.active_seq++;
        job.seq = g_app.active_seq;
    }
    if (g_fetch_queue) {
        xQueueSend(g_fetch_queue, &job, 0);
    }
}

void fetch_worker_task(void* /*arg*/) {
    FetchJob job;
    while (true) {
        if (xQueueReceive(g_fetch_queue, &job, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        // Coalesce rapid taps so only the latest region request runs
        while (xQueueReceive(g_fetch_queue, &job, 0) == pdTRUE) {
        }

        std::vector<XTrend> fetched;
        std::string updated_utc;
        std::string err;
        bool ok = trends_fetch(job.region, fetched, updated_utc, err);

        std::lock_guard<std::mutex> lk(g_app.mu);
        if (job.seq != g_app.active_seq) continue;
        g_app.loading = false;
        g_app.last_fetch_ms = millis_now();
        if (ok) {
            g_app.trends = std::move(fetched);
            if (!updated_utc.empty()) g_app.updated_utc = std::move(updated_utc);
            g_app.err.clear();
            if (!job.silent) {
                g_app.list_page = 0;
            }
            if (g_app.selected_idx >= static_cast<int>(g_app.trends.size())) {
                g_app.view = ViewMode::LIST;
                g_app.selected_idx = -1;
            }
        } else if (!job.silent) {
            g_app.err = err;
        }
        g_app.needs_redraw = true;
    }
}

int cmd_xt_refresh(int /*argc*/, char** /*argv*/, eh_out_t* out) {
    TrendRegion r = TrendRegion::GLOBAL;
    {
        std::lock_guard<std::mutex> lk(g_app.mu);
        r = g_app.region;
    }
    enqueue_fetch(r, true, false);
    eh_outf(out, "refresh queued (%s)\n", region_full_name(r));
    return 0;
}

void handle_swipe(int dx, int dy, int start_y) {
    const int adx = std::abs(dx);
    const int ady = std::abs(dy);

    ViewMode view;
    TrendRegion region;
    int list_page;
    int selected_idx;
    int total_trends;
    int list_pages;
    {
        std::lock_guard<std::mutex> lk(g_app.mu);
        view = g_app.view;
        region = g_app.region;
        list_page = g_app.list_page;
        selected_idx = g_app.selected_idx;
        total_trends = static_cast<int>(g_app.trends.size());
        list_pages = std::max(1, (total_trends + kTrendsPerPage - 1) / kTrendsPerPage);
    }

    if (adx >= ady) {
        if (dx < -55) {
            // Swipe Left -> Next page (List) or Next trend (Detail)
            std::lock_guard<std::mutex> lk(g_app.mu);
            if (view == ViewMode::LIST && list_page + 1 < list_pages) {
                g_app.list_page++;
                g_app.needs_redraw = true;
            } else if (view == ViewMode::DETAIL && selected_idx + 1 < total_trends) {
                g_app.selected_idx++;
                g_app.needs_redraw = true;
            }
        } else if (dx > 55) {
            // Swipe Right -> Prev page (List) or Prev trend / Back (Detail)
            std::lock_guard<std::mutex> lk(g_app.mu);
            if (view == ViewMode::LIST && list_page > 0) {
                g_app.list_page--;
                g_app.needs_redraw = true;
            } else if (view == ViewMode::DETAIL) {
                if (selected_idx > 0) {
                    g_app.selected_idx--;
                    g_app.needs_redraw = true;
                } else {
                    g_app.view = ViewMode::LIST;
                    g_app.needs_redraw = true;
                }
            }
        }
    } else {
        if (dy < -75) {
            // Swipe Up -> Next page / Next trend
            std::lock_guard<std::mutex> lk(g_app.mu);
            if (view == ViewMode::LIST && list_page + 1 < list_pages) {
                g_app.list_page++;
                g_app.needs_redraw = true;
            } else if (view == ViewMode::DETAIL && selected_idx + 1 < total_trends) {
                g_app.selected_idx++;
                g_app.needs_redraw = true;
            }
        } else if (dy > 75) {
            // Swipe Down -> Pull-to-refresh on List Page 1, Prev page otherwise, or Back in Detail
            if (view == ViewMode::DETAIL) {
                std::lock_guard<std::mutex> lk(g_app.mu);
                g_app.view = ViewMode::LIST;
                g_app.needs_redraw = true;
            } else if (list_page == 0 || start_y < 240) {
                enqueue_fetch(region, true, false);
            } else {
                std::lock_guard<std::mutex> lk(g_app.mu);
                if (g_app.list_page > 0) {
                    g_app.list_page--;
                    g_app.needs_redraw = true;
                }
            }
        }
    }
}

void handle_tap(int x, int y) {
    // Top Status Bar tap -> clean full EPD refresh + live Wi-Fi/battery update
    if (y < kStatusBarH) {
        std::lock_guard<std::mutex> lk(g_app.mu);
        g_app.needs_redraw = true;
        g_app.needs_full_refresh = true;
        return;
    }

    ViewMode view;
    TrendRegion region;
    int list_page;
    int selected_idx;
    int total_trends;
    int list_pages;
    {
        std::lock_guard<std::mutex> lk(g_app.mu);
        view = g_app.view;
        region = g_app.region;
        list_page = g_app.list_page;
        selected_idx = g_app.selected_idx;
        total_trends = static_cast<int>(g_app.trends.size());
        list_pages = std::max(1, (total_trends + kTrendsPerPage - 1) / kTrendsPerPage);
    }

    // Sub-bar taps
    if (y >= kSubBarY && y < kContentY) {
        if (view == ViewMode::LIST) {
            if (x >= 448) {
                enqueue_fetch(region, true, false);
                return;
            }
            int tab = (x - 12) / 108;
            if (tab >= 0 && tab < 4) {
                enqueue_fetch(static_cast<TrendRegion>(tab), false, false);
            }
        } else {
            if (x < 150) {
                std::lock_guard<std::mutex> lk(g_app.mu);
                g_app.view = ViewMode::LIST;
                g_app.needs_redraw = true;
            } else {
                std::lock_guard<std::mutex> lk(g_app.mu);
                g_app.needs_redraw = true;
                g_app.needs_full_refresh = true;
            }
        }
        return;
    }

    // Bottom Navigation Bar taps
    if (y >= kNavBarY) {
        if (x < 160) {
            std::lock_guard<std::mutex> lk(g_app.mu);
            if (view == ViewMode::LIST && list_page > 0) {
                g_app.list_page--;
                g_app.needs_redraw = true;
            } else if (view == ViewMode::DETAIL) {
                if (selected_idx > 0) {
                    g_app.selected_idx--;
                    g_app.needs_redraw = true;
                } else {
                    g_app.view = ViewMode::LIST;
                    g_app.needs_redraw = true;
                }
            }
        } else if (x > kScreenW - 160) {
            std::lock_guard<std::mutex> lk(g_app.mu);
            if (view == ViewMode::LIST && list_page + 1 < list_pages) {
                g_app.list_page++;
                g_app.needs_redraw = true;
            } else if (view == ViewMode::DETAIL && selected_idx + 1 < total_trends) {
                g_app.selected_idx++;
                g_app.needs_redraw = true;
            }
        }
        return;
    }

    // Content Area taps
    if (view == ViewMode::LIST) {
        int card = (y - kContentY) / kTrendCardH;
        if (card >= 0 && card < kTrendsPerPage) {
            int idx = list_page * kTrendsPerPage + card;
            std::lock_guard<std::mutex> lk(g_app.mu);
            if (idx >= 0 && idx < static_cast<int>(g_app.trends.size())) {
                g_app.selected_idx = idx;
                g_app.view = ViewMode::DETAIL;
                g_app.needs_redraw = true;
            }
        }
    } else {
        // Tap right edge -> next trend, left edge -> prev trend
        std::lock_guard<std::mutex> lk(g_app.mu);
        if (x > (kScreenW * 3) / 4 && selected_idx + 1 < total_trends) {
            g_app.selected_idx++;
            g_app.needs_redraw = true;
        } else if (x < kScreenW / 4 && selected_idx > 0) {
            g_app.selected_idx--;
            g_app.needs_redraw = true;
        }
    }
}

void ui_task(void* /*arg*/) {
    gpio_reset_pin(kPinUsbDet);
    gpio_set_direction(kPinUsbDet, GPIO_MODE_INPUT);

    auto cfg = M5.config();
    M5.begin(cfg);
    M5.Display.setRotation(0);  // Portrait 540x960

    if (!g_ui.init()) {
        ESP_LOGE(TAG, "Failed to allocate PaperUi sprite in PSRAM");
        vTaskDelete(nullptr);
        return;
    }

    StatusInfo last_status = sample_status("");
    bool initial_fetch_started = false;
    int64_t last_status_check_ms = 0;

    bool touching = false;
    int start_x = 0, start_y = 0;
    int last_x = 0, last_y = 0;

    g_ui.render_list(last_status, TrendRegion::GLOBAL, {}, 0, "Connecting to Wi-Fi...", true);
    {
        std::lock_guard<std::mutex> lk(g_app.mu);
        g_app.needs_redraw = false;
        g_app.needs_full_refresh = false;
    }

    while (true) {
        M5.update();

        // Touch & gesture state machine
        if (M5.Touch.getCount() > 0) {
            auto t = M5.Touch.getDetail();
            if (!touching) {
                touching = true;
                start_x = t.x;
                start_y = t.y;
                last_x = t.x;
                last_y = t.y;
            } else {
                last_x = t.x;
                last_y = t.y;
            }
        } else if (touching) {
            touching = false;
            int dx = last_x - start_x;
            int dy = last_y - start_y;
            if (std::abs(dx) >= 55 || std::abs(dy) >= 75) {
                ESP_LOGI(TAG, "Swipe dx=%d dy=%d from (%d,%d)", dx, dy, start_x, start_y);
                handle_swipe(dx, dy, start_y);
            } else {
                ESP_LOGI(TAG, "Tap (%d,%d)", start_x, start_y);
                handle_tap(start_x, start_y);
            }
        }

        // Poll Wi-Fi & battery periodically + trigger 10-min auto-refresh
        int64_t now_ms = millis_now();
        int64_t poll_interval = initial_fetch_started ? 15000 : 1000;
        if (now_ms - last_status_check_ms >= poll_interval) {
            last_status_check_ms = now_ms;
            std::string upd;
            TrendRegion cur_region = TrendRegion::GLOBAL;
            int64_t last_fetch = 0;
            bool is_loading = false;
            {
                std::lock_guard<std::mutex> lk(g_app.mu);
                upd = g_app.updated_utc;
                cur_region = g_app.region;
                last_fetch = g_app.last_fetch_ms;
                is_loading = g_app.loading;
            }
            StatusInfo cur = sample_status(upd);

            if (!initial_fetch_started && cur.wifi_connected) {
                initial_fetch_started = true;
                last_status = cur;
                ESP_LOGI(TAG, "Wi-Fi connected (%s, %d dBm), fetching X Trends",
                         cur.wifi_ssid.c_str(), cur.wifi_rssi);
                enqueue_fetch(TrendRegion::GLOBAL, false, false);
            } else {
                if (initial_fetch_started && cur.wifi_connected && !is_loading &&
                    last_fetch > 0 && (now_ms - last_fetch >= kAutoRefreshMs)) {
                    enqueue_fetch(cur_region, true, true);
                }
                if (!cur.visually_equal(last_status)) {
                    last_status = cur;
                    bool pending_full = false;
                    {
                        std::lock_guard<std::mutex> lk(g_app.mu);
                        pending_full = g_app.needs_redraw;
                    }
                    if (!pending_full) {
                        g_ui.update_status_bar_only(last_status);
                    }
                } else {
                    last_status = cur;
                }
            }
        }

        // Full screen redraw when state changed
        bool do_redraw = false;
        bool do_full = false;
        ViewMode view = ViewMode::LIST;
        TrendRegion region = TrendRegion::GLOBAL;
        int list_page = 0;
        int selected_idx = -1;
        bool loading = false;
        std::string err;
        std::string updated_utc;
        std::vector<XTrend> trends_copy;

        {
            std::lock_guard<std::mutex> lk(g_app.mu);
            if (g_app.needs_redraw) {
                do_redraw = true;
                do_full = g_app.needs_full_refresh;
                view = g_app.view;
                region = g_app.region;
                list_page = g_app.list_page;
                selected_idx = g_app.selected_idx;
                loading = g_app.loading;
                err = g_app.err;
                updated_utc = g_app.updated_utc;
                trends_copy = g_app.trends;
                g_app.needs_redraw = false;
                g_app.needs_full_refresh = false;
            }
        }

        if (do_redraw) {
            last_status = sample_status(updated_utc);
            if (view == ViewMode::LIST) {
                std::string overlay;
                if (!last_status.wifi_connected && trends_copy.empty()) {
                    overlay = "Connecting to Wi-Fi...";
                } else if (loading) {
                    overlay = std::string("Loading ") + region_full_name(region) + " X Trends...";
                } else if (!err.empty() && trends_copy.empty()) {
                    overlay = err + "\nSwipe down or tap Sync to retry";
                }
                g_ui.render_list(last_status, region, trends_copy, list_page, overlay, do_full);
            } else if (selected_idx >= 0 && selected_idx < static_cast<int>(trends_copy.size())) {
                g_ui.render_detail(last_status, region, trends_copy[selected_idx],
                                   selected_idx, static_cast<int>(trends_copy.size()), do_full);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

}  // namespace

extern "C" void app_main(void) {
    ESP_ERROR_CHECK(eh_agent_start());
    ESP_ERROR_CHECK(eh_manage_wifi());
    eh_cmd_register("xt_refresh", "Refresh current X Trends region", cmd_xt_refresh);

    g_fetch_queue = xQueueCreate(8, sizeof(FetchJob));
    xTaskCreatePinnedToCore(fetch_worker_task, "xt_net", 12288, nullptr, 4, nullptr, 0);
    xTaskCreatePinnedToCore(ui_task, "xt_ui", 12288, nullptr, 5, nullptr, 1);
}
