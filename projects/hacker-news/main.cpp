#include <M5Unified.hpp>
#include <algorithm>
#include <cstdio>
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

#include "hn_api.h"
#include "hn_types.h"
#include "ui.h"

static const char* TAG = "hn_reader";

// Official M5PaperS3-UserDemo USB detect pin (GPIO5: 1 = USB connected)
static constexpr gpio_num_t kPinUsbDet = GPIO_NUM_5;

namespace {

enum class ViewMode {
    LIST,
    DETAIL,
};

enum class NetJobKind {
    FETCH_FEED,
    FETCH_COMMENTS,
};

struct NetJob {
    NetJobKind kind;
    HnFeed feed;
    char object_id[32];
    uint32_t seq;
};

struct AppState {
    std::mutex mu;
    ViewMode view = ViewMode::LIST;
    HnFeed feed = HnFeed::TOP;
    int list_page = 0;
    int detail_page = 0;
    int selected_story = -1;

    std::vector<HnStory> stories;
    std::vector<HnComment> comments;
    std::string comments_story_id;

    bool feed_loading = false;
    std::string feed_err;
    bool comments_loading = false;
    std::string comments_err;

    int64_t server_epoch = 0;
    uint32_t active_feed_seq = 0;
    uint32_t active_comment_seq = 0;

    bool needs_redraw = true;
    bool needs_full_refresh = true;
    bool detail_layout_dirty = false;
};

AppState g_app;
PaperUi g_ui;
QueueHandle_t g_net_queue = nullptr;

int64_t millis_now() {
    return esp_timer_get_time() / 1000LL;
}

// Read live Wi-Fi (SDK-managed via eh_agent) and PaperS3 battery/charging status
// Referencing M5Unified Power_Class (GPIO3 ADC1 + GPIO4 CHG_STAT) & M5PaperS3-UserDemo (GPIO5 USB_DET)
StatusInfo sample_status(int64_t server_epoch) {
    StatusInfo st;
    st.server_epoch = server_epoch;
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
        // Fallback linear LiPo estimate (3.30V -> 0%, 4.20V -> 100%)
        int pct = (st.battery_mv - 3300) * 100 / (4200 - 3300);
        st.battery_pct = std::max(0, std::min(100, pct));
    }
    st.charging = (M5.Power.isCharging() == m5::Power_Class::is_charging_t::is_charging);
    st.usb_connected = (gpio_get_level(kPinUsbDet) == 1);
    return st;
}

void enqueue_feed_fetch(HnFeed feed, bool full_refresh) {
    NetJob job = {};
    job.kind = NetJobKind::FETCH_FEED;
    job.feed = feed;
    {
        std::lock_guard<std::mutex> lk(g_app.mu);
        g_app.feed = feed;
        g_app.list_page = 0;
        g_app.view = ViewMode::LIST;
        g_app.feed_loading = true;
        g_app.feed_err.clear();
        g_app.active_feed_seq++;
        job.seq = g_app.active_feed_seq;
        g_app.needs_redraw = true;
        if (full_refresh) g_app.needs_full_refresh = true;
    }
    if (g_net_queue) {
        xQueueSend(g_net_queue, &job, 0);
    }
}

void enqueue_comments_fetch(const std::string& object_id) {
    NetJob job = {};
    job.kind = NetJobKind::FETCH_COMMENTS;
    snprintf(job.object_id, sizeof(job.object_id), "%s", object_id.c_str());
    {
        std::lock_guard<std::mutex> lk(g_app.mu);
        g_app.comments.clear();
        g_app.comments_story_id = object_id;
        g_app.comments_loading = true;
        g_app.comments_err.clear();
        g_app.active_comment_seq++;
        job.seq = g_app.active_comment_seq;
        g_app.detail_layout_dirty = true;
        g_app.needs_redraw = true;
    }
    if (g_net_queue) {
        xQueueSend(g_net_queue, &job, 0);
    }
}

void net_worker_task(void* /*arg*/) {
    NetJob job;
    while (true) {
        if (xQueueReceive(g_net_queue, &job, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        // Coalesce queued jobs so rapid tab taps only fetch the latest request
        while (xQueueReceive(g_net_queue, &job, 0) == pdTRUE) {
        }

        if (job.kind == NetJobKind::FETCH_FEED) {
            std::vector<HnStory> fetched;
            int64_t epoch = 0;
            std::string err;
            bool ok = hn_fetch_feed(job.feed, fetched, epoch, err);

            std::lock_guard<std::mutex> lk(g_app.mu);
            if (job.seq != g_app.active_feed_seq) continue;
            g_app.feed_loading = false;
            if (epoch > 0) g_app.server_epoch = epoch;
            if (ok) {
                g_app.stories = std::move(fetched);
                g_app.feed_err.clear();
                g_app.list_page = 0;
            } else {
                g_app.feed_err = err;
            }
            g_app.needs_redraw = true;
        } else if (job.kind == NetJobKind::FETCH_COMMENTS) {
            std::vector<HnComment> fetched;
            int64_t epoch = 0;
            std::string err;
            bool ok = hn_fetch_comments(job.object_id, fetched, epoch, err);

            std::lock_guard<std::mutex> lk(g_app.mu);
            if (job.seq != g_app.active_comment_seq) continue;
            g_app.comments_loading = false;
            if (epoch > 0) g_app.server_epoch = epoch;
            if (ok) {
                g_app.comments = std::move(fetched);
                g_app.comments_err.clear();
            } else {
                g_app.comments_err = err;
            }
            g_app.detail_layout_dirty = true;
            g_app.needs_redraw = true;
        }
    }
}

// EspHub remote command: refresh current feed remotely
int cmd_hn_refresh(int /*argc*/, char** /*argv*/, eh_out_t* out) {
    HnFeed cur = HnFeed::TOP;
    {
        std::lock_guard<std::mutex> lk(g_app.mu);
        cur = g_app.feed;
    }
    enqueue_feed_fetch(cur, true);
    eh_outf(out, "refresh queued (%s)\n", hn_feed_name(cur));
    return 0;
}

void handle_swipe(int dx, int dy, int start_y) {
    const int adx = std::abs(dx);
    const int ady = std::abs(dy);

    ViewMode view;
    HnFeed feed;
    int list_page;
    int detail_page;
    int list_pages;
    int detail_pages = g_ui.detail_page_count();
    {
        std::lock_guard<std::mutex> lk(g_app.mu);
        view = g_app.view;
        feed = g_app.feed;
        list_page = g_app.list_page;
        detail_page = g_app.detail_page;
        list_pages = std::max(1, static_cast<int>((g_app.stories.size() + kStoriesPerPage - 1) / kStoriesPerPage));
    }

    if (adx >= ady) {
        // Horizontal swipe
        if (dx < -55) {
            // Swipe Left -> Next page
            std::lock_guard<std::mutex> lk(g_app.mu);
            if (view == ViewMode::LIST && list_page + 1 < list_pages) {
                g_app.list_page++;
                g_app.needs_redraw = true;
            } else if (view == ViewMode::DETAIL && detail_page + 1 < detail_pages) {
                g_app.detail_page++;
                g_app.needs_redraw = true;
            }
        } else if (dx > 55) {
            // Swipe Right -> Previous page (or Back from Detail Page 1)
            std::lock_guard<std::mutex> lk(g_app.mu);
            if (view == ViewMode::LIST && list_page > 0) {
                g_app.list_page--;
                g_app.needs_redraw = true;
            } else if (view == ViewMode::DETAIL) {
                if (detail_page > 0) {
                    g_app.detail_page--;
                    g_app.needs_redraw = true;
                } else {
                    g_app.view = ViewMode::LIST;
                    g_app.needs_redraw = true;
                }
            }
        }
    } else {
        // Vertical swipe
        if (dy < -75) {
            // Swipe Up -> Next page
            std::lock_guard<std::mutex> lk(g_app.mu);
            if (view == ViewMode::LIST && list_page + 1 < list_pages) {
                g_app.list_page++;
                g_app.needs_redraw = true;
            } else if (view == ViewMode::DETAIL && detail_page + 1 < detail_pages) {
                g_app.detail_page++;
                g_app.needs_redraw = true;
            }
        } else if (dy > 75) {
            // Swipe Down -> Pull-to-refresh on List Page 1, or Prev page otherwise
            if (view == ViewMode::LIST && (list_page == 0 || start_y < 240)) {
                enqueue_feed_fetch(feed, true);
            } else {
                std::lock_guard<std::mutex> lk(g_app.mu);
                if (view == ViewMode::LIST && list_page > 0) {
                    g_app.list_page--;
                    g_app.needs_redraw = true;
                } else if (view == ViewMode::DETAIL && detail_page > 0) {
                    g_app.detail_page--;
                    g_app.needs_redraw = true;
                }
            }
        }
    }
}

void handle_tap(int x, int y) {
    // Top Status Bar tap -> clean full EPD refresh + status update
    if (y < kStatusBarH) {
        std::lock_guard<std::mutex> lk(g_app.mu);
        g_app.needs_redraw = true;
        g_app.needs_full_refresh = true;
        return;
    }

    ViewMode view;
    HnFeed feed;
    int list_page;
    int detail_page;
    int list_pages;
    int detail_pages = g_ui.detail_page_count();
    {
        std::lock_guard<std::mutex> lk(g_app.mu);
        view = g_app.view;
        feed = g_app.feed;
        list_page = g_app.list_page;
        detail_page = g_app.detail_page;
        list_pages = std::max(1, static_cast<int>((g_app.stories.size() + kStoriesPerPage - 1) / kStoriesPerPage));
    }

    // Sub-bar taps (Feed tabs / Sync in LIST, Back in DETAIL)
    if (y >= kSubBarY && y < kContentY) {
        if (view == ViewMode::LIST) {
            if (x >= 448) {
                enqueue_feed_fetch(feed, true);
                return;
            }
            int tab = (x - 12) / 108;
            if (tab >= 0 && tab < 4) {
                HnFeed next_feed = static_cast<HnFeed>(tab);
                enqueue_feed_fetch(next_feed, false);
            }
        } else {
            if (x < 150) {
                std::lock_guard<std::mutex> lk(g_app.mu);
                g_app.view = ViewMode::LIST;
                g_app.needs_redraw = true;
            } else {
                // Tap right side of detail header -> clean full refresh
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
                if (detail_page > 0) {
                    g_app.detail_page--;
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
            } else if (view == ViewMode::DETAIL && detail_page + 1 < detail_pages) {
                g_app.detail_page++;
                g_app.needs_redraw = true;
            }
        }
        return;
    }

    // Main Content Area taps
    if (view == ViewMode::LIST) {
        int card = (y - kContentY) / kStoryCardH;
        if (card >= 0 && card < kStoriesPerPage) {
            int story_idx = list_page * kStoriesPerPage + card;
            std::string oid;
            bool need_fetch = false;
            {
                std::lock_guard<std::mutex> lk(g_app.mu);
                if (story_idx >= 0 && story_idx < static_cast<int>(g_app.stories.size())) {
                    g_app.selected_story = story_idx;
                    g_app.detail_page = 0;
                    g_app.view = ViewMode::DETAIL;
                    oid = g_app.stories[story_idx].object_id;
                    need_fetch = (g_app.comments_story_id != oid || g_app.comments.empty());
                    g_app.detail_layout_dirty = true;
                    g_app.needs_redraw = true;
                }
            }
            if (!oid.empty() && need_fetch) {
                enqueue_comments_fetch(oid);
            }
        }
    } else {
        // In Detail view, tap right third -> Next page, tap left third -> Prev page (Kindle style)
        std::lock_guard<std::mutex> lk(g_app.mu);
        if (x > (kScreenW * 2) / 3 && detail_page + 1 < detail_pages) {
            g_app.detail_page++;
            g_app.needs_redraw = true;
        } else if (x < kScreenW / 3 && detail_page > 0) {
            g_app.detail_page--;
            g_app.needs_redraw = true;
        }
    }
}

void ui_task(void* /*arg*/) {
    // Configure USB detect pin (matching official M5PaperS3-UserDemo)
    gpio_reset_pin(kPinUsbDet);
    gpio_set_direction(kPinUsbDet, GPIO_MODE_INPUT);

    auto cfg = M5.config();
    M5.begin(cfg);
    M5.Display.setRotation(0);  // Portrait 540x960 for comfortable reading

    if (!g_ui.init()) {
        ESP_LOGE(TAG, "Failed to allocate PaperUi sprite in PSRAM");
        vTaskDelete(nullptr);
        return;
    }

    StatusInfo last_status = sample_status(0);
    bool initial_fetch_started = false;
    int64_t last_status_check_ms = 0;

    // Touch gesture tracking
    bool touching = false;
    int start_x = 0, start_y = 0;
    int last_x = 0, last_y = 0;

    // Render initial connecting screen immediately
    g_ui.render_list(last_status, HnFeed::TOP, {}, 0, "Connecting to Wi-Fi...", true);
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

        // Poll Wi-Fi & battery status periodically (every 1s until connected, then every 15s)
        int64_t now_ms = millis_now();
        int64_t poll_interval = initial_fetch_started ? 15000 : 1000;
        if (now_ms - last_status_check_ms >= poll_interval) {
            last_status_check_ms = now_ms;
            int64_t epoch = 0;
            {
                std::lock_guard<std::mutex> lk(g_app.mu);
                epoch = g_app.server_epoch;
            }
            StatusInfo cur = sample_status(epoch);

            if (!initial_fetch_started && cur.wifi_connected) {
                initial_fetch_started = true;
                last_status = cur;
                ESP_LOGI(TAG, "Wi-Fi connected (%s, %d dBm), fetching Top stories",
                         cur.wifi_ssid.c_str(), cur.wifi_rssi);
                enqueue_feed_fetch(HnFeed::TOP, false);
            } else if (!cur.visually_equal(last_status)) {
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

        // Redraw full screen when UI state changed
        bool do_redraw = false;
        bool do_full = false;
        bool layout_dirty = false;
        ViewMode view = ViewMode::LIST;
        HnFeed feed = HnFeed::TOP;
        int list_page = 0;
        int detail_page = 0;
        int selected_story = -1;
        bool feed_loading = false;
        std::string feed_err;
        bool comments_loading = false;
        std::string comments_err;
        int64_t server_epoch = 0;
        std::vector<HnStory> stories_copy;
        std::vector<HnComment> comments_copy;

        {
            std::lock_guard<std::mutex> lk(g_app.mu);
            if (g_app.needs_redraw) {
                do_redraw = true;
                do_full = g_app.needs_full_refresh;
                layout_dirty = g_app.detail_layout_dirty;
                view = g_app.view;
                feed = g_app.feed;
                list_page = g_app.list_page;
                detail_page = g_app.detail_page;
                selected_story = g_app.selected_story;
                feed_loading = g_app.feed_loading;
                feed_err = g_app.feed_err;
                comments_loading = g_app.comments_loading;
                comments_err = g_app.comments_err;
                server_epoch = g_app.server_epoch;
                stories_copy = g_app.stories;
                if (view == ViewMode::DETAIL && layout_dirty) {
                    comments_copy = g_app.comments;
                }
                g_app.needs_redraw = false;
                g_app.needs_full_refresh = false;
                g_app.detail_layout_dirty = false;
            }
        }

        if (do_redraw) {
            last_status = sample_status(server_epoch);
            if (view == ViewMode::LIST) {
                std::string overlay;
                if (!last_status.wifi_connected && stories_copy.empty()) {
                    overlay = "Connecting to Wi-Fi...";
                } else if (feed_loading) {
                    overlay = std::string("Loading ") + hn_feed_name(feed) + " stories...";
                } else if (!feed_err.empty() && stories_copy.empty()) {
                    overlay = feed_err + "\nSwipe down or tap Sync to retry";
                }
                g_ui.render_list(last_status, feed, stories_copy, list_page, overlay, do_full);
            } else if (selected_story >= 0 && selected_story < static_cast<int>(stories_copy.size())) {
                const HnStory& st = stories_copy[selected_story];
                if (layout_dirty) {
                    g_ui.build_detail_layout(st, comments_copy, comments_loading, comments_err, server_epoch);
                }
                g_ui.render_detail(last_status, st, detail_page, do_full);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

}  // namespace

extern "C" void app_main(void) {
    // 1. Start EspHub agent & SDK-managed Wi-Fi first so OTA and remote logs always work
    ESP_ERROR_CHECK(eh_agent_start());
    ESP_ERROR_CHECK(eh_manage_wifi());
    eh_cmd_register("hn_refresh", "Refresh current Hacker News feed", cmd_hn_refresh);

    // 2. Start background HTTPS fetch worker (Core 0) & EPD/Touch UI task (Core 1)
    g_net_queue = xQueueCreate(8, sizeof(NetJob));
    xTaskCreatePinnedToCore(net_worker_task, "hn_net", 12288, nullptr, 4, nullptr, 0);
    xTaskCreatePinnedToCore(ui_task, "hn_ui", 12288, nullptr, 5, nullptr, 1);
}
