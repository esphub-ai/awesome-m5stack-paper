#include <M5Unified.h>

#include "driver/rtc_io.h"
#include "eh_agent.h"
#include "eh_agent_ext.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "screen.hpp"

#include <algorithm>
#include <ctime>
#include <cstring>
#include <string>
#include <vector>

namespace {
constexpr char tag[] = "github_trending";
constexpr int screen_w = 400, screen_h = 600;
constexpr uint64_t refresh_s = 86400;
// Buttons: A = GPIO10, B = GPIO9, C (top) = GPIO1. Any of them wakes the board.
constexpr gpio_num_t key_pins[] = {GPIO_NUM_10, GPIO_NUM_9, GPIO_NUM_1};
constexpr uint64_t wake_keys = (1ULL << GPIO_NUM_10) | (1ULL << GPIO_NUM_9) | (1ULL << GPIO_NUM_1);

M5Canvas canvas(&M5.Display);
int64_t ms() { return esp_timer_get_time() / 1000; }

struct Body {
    uint8_t *data = nullptr;
    size_t len = 0, cap = 0;
    Body() = default;
    Body(const Body &) = delete;
    Body &operator=(const Body &) = delete;
    ~Body() { heap_caps_free(data); }
    bool append(const char *p, size_t n) {
        if (len + n + 1 > cap) {
            size_t want = std::max(cap * 2, len + n + 1);
            void *grown = heap_caps_realloc(data, want, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!grown) return false;
            data = static_cast<uint8_t *>(grown);
            cap = want;
        }
        memcpy(data + len, p, n);
        len += n;
        data[len] = 0;
        return true;
    }
};

// GET url into body. Returns the HTTP status, or -1 on a transport or size failure.
int http_get(const char *url, size_t limit, Body &body) {
    static std::string agent = std::string("paper-github-trending/") + esp_app_get_description()->version;
    esp_http_client_config_t config{};
    config.url = url;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.timeout_ms = 25000;
    config.user_agent = agent.c_str();
    config.buffer_size = 4096;
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return -1;
    int status = -1;
    if (esp_http_client_open(client, 0) == ESP_OK && esp_http_client_fetch_headers(client) >= 0) {
        status = esp_http_client_get_status_code(client);
        if (status == 200) {
            char chunk[4096];
            for (;;) {
                int n = esp_http_client_read(client, chunk, sizeof(chunk));
                if (n < 0) { status = -1; break; }
                if (n == 0) {
                    if (!esp_http_client_is_complete_data_received(client)) status = -1;
                    break;
                }
                if (body.len + n > limit || !body.append(chunk, n)) { status = -1; break; }
            }
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    ESP_LOGI(tag, "GET %s -> %d (%u bytes)", url, status, unsigned(body.len));
    return status;
}

int show() {
    const int64_t began = ms();
    M5.Display.setEpdMode(epd_mode_t::epd_quality);
    M5.Display.startWrite();
    canvas.pushSprite(0, 0);
    M5.Display.endWrite();
    M5.Display.display();
    vTaskDelay(pdMS_TO_TICKS(50));
    while (M5.Display.displayBusy()) {

        vTaskDelay(pdMS_TO_TICKS(20));
    }
    M5.Display.waitDisplay();
    return int(ms() - began);
}

bool wait_for_ip(int64_t timeout_ms) {
    const int64_t end = ms() + timeout_ms;
    while (!eh_net_has_ip()) {
        if (ms() >= end) return false;

        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return true;
}

[[noreturn]] void deep_sleep(uint64_t seconds) {
    ESP_LOGI(tag, "sleeping for %u s", unsigned(seconds));
    vTaskDelay(pdMS_TO_TICKS(1500));
    M5.Power.M5pm1.setLDOOutput(false);  // RGB LED power; M5.begin() enables it again on wake
    ESP_ERROR_CHECK(esp_sleep_enable_timer_wakeup(seconds * 1000000ULL));
    ESP_ERROR_CHECK(esp_sleep_enable_ext1_wakeup_io(wake_keys, ESP_EXT1_WAKEUP_ANY_LOW));
    for (auto pin : key_pins) {
        ESP_ERROR_CHECK(rtc_gpio_pullup_en(pin));
        ESP_ERROR_CHECK(rtc_gpio_pulldown_dis(pin));
    }
    M5.Display.sleep();
    M5.Display.waitDisplay();
    esp_deep_sleep_start();
}
}  // namespace

extern "C" void app_main(void) {
    const auto cause = esp_sleep_get_wakeup_cause();
    const bool timer = cause == ESP_SLEEP_WAKEUP_TIMER;
    const bool key = cause == ESP_SLEEP_WAKEUP_EXT1;
    if (timer || key) {
        for (auto pin : key_pins) rtc_gpio_deinit(pin);
    }
    auto config = M5.config();
    config.clear_display = false;
    config.internal_mic = false;
    config.internal_spk = false;
    M5.begin(config);
    if (M5.getBoard() != m5::board_t::board_M5PaperColor) ESP_LOGE(tag, "unexpected board %d", int(M5.getBoard()));

    ESP_ERROR_CHECK(eh_agent_start());
    ESP_ERROR_CHECK(eh_manage_wifi());
    M5.Display.setAutoDisplay(false);
    canvas.setColorDepth(16);
    canvas.setPsram(true);
    if (!canvas.createSprite(screen_w, screen_h)) abort();
    std::vector<Repository> rows;
    std::string issue;
    if (wait_for_ip(60000)) {
        Body page;
        if (http_get("https://github.com/trending?since=daily", 1536*1024, page)==200 && page.data) {
            rows = ranking(reinterpret_cast<const char *>(page.data));
            char date[32]{};
            time_t now = time(nullptr);
            if (now > 1700000000) strftime(date,sizeof date,"%Y-%m-%d UTC",gmtime(&now));
            issue = date;
        }
        if (rows.empty()) {
            for (const char *url : {
                    "https://mshibanami.github.io/GitHubTrendingRSS/daily/all.xml",
                    "https://fastly.jsdelivr.net/gh/mshibanami/GitHubTrendingRSS@generated-feeds/daily/all.xml"}) {
                Body feed;
                if (http_get(url, 2500*1024, feed)==200 && feed.data) {
                    rows = rss_ranking(reinterpret_cast<const char *>(feed.data),issue);
                    if (!rows.empty()) break;
                }
            }
        }
    }
    if (!rows.empty()) {
        draw_ranking(canvas, rows, issue);
        int elapsed = show();
        ESP_LOGI(tag,"displayed %u repositories, first=%s, panel_ms=%d",unsigned(rows.size()),rows[0].name.c_str(),elapsed);
        eh_event("trending.displayed", "{}");
    } else {
        ESP_LOGW(tag,"all ranking sources unavailable; previous screen retained");
    }
    deep_sleep(refresh_s);
}
