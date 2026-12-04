#include "status.h"

#include <M5Unified.hpp>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/time.h>
#include "driver/gpio.h"
#include "eh_agent.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_wifi.h"

extern "C" esp_err_t eh_wifi_set_managed(bool enabled);

namespace status {
namespace {
constexpr char tag[] = "status";
constexpr gpio_num_t chgStatePin = GPIO_NUM_4;   // 0: charging, 1: full/not charging
constexpr gpio_num_t usbDetectPin = GPIO_NUM_5;  // 1: USB-IN
constexpr adc_channel_t batChannel = ADC_CHANNEL_2; // GPIO3 on ESP32-S3

m5::RTC_Class rtc;
bool rtcReady;
bool wifiOn;
bool sntpStarted;
std::atomic<bool> rtcSyncPending{false};
adc_oneshot_unit_handle_t adcUnit;
adc_cali_handle_t adcCali;

void onTimeSync(struct timeval *) {
    // Runs on lwIP tcpip_thread: never touch I2C_NUM_1 here (shared with GT911/BMI270).
    // Defer the BM8563 write to app_main via syncRtcIfPending().
    rtcSyncPending.store(true, std::memory_order_release);
}

void startSntp() {
    if (sntpStarted) return;
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "ntp.aliyun.com");
    esp_sntp_setservername(1, "pool.ntp.org");
    esp_sntp_set_time_sync_notification_cb(onTimeSync);
    esp_sntp_init();
    sntpStarted = true;
}

void seedClockFromRtc() {
    if (!rtcReady) return;
    m5::rtc_datetime_t dt{};
    if (!rtc.getDateTime(&dt)) return;
    if (dt.date.year < 2024 || dt.date.year > 2099 ||
        dt.date.month < 1 || dt.date.month > 12 ||
        dt.date.date < 1 || dt.date.date > 31 ||
        dt.time.hours < 0 || dt.time.hours > 23 ||
        dt.time.minutes < 0 || dt.time.minutes > 59 ||
        dt.time.seconds < 0 || dt.time.seconds > 59) {
        return;
    }
    struct tm t{};
    t.tm_year = dt.date.year - 1900;
    t.tm_mon = dt.date.month - 1;
    t.tm_mday = dt.date.date;
    t.tm_hour = dt.time.hours;
    t.tm_min = dt.time.minutes;
    t.tm_sec = dt.time.seconds;
    const time_t epoch = mktime(&t);
    if (epoch > 0) {
        struct timeval tv{epoch, 0};
        settimeofday(&tv, nullptr);
        ESP_LOGI(tag, "Loaded RTC time %04d-%02d-%02d %02d:%02d",
                 dt.date.year, dt.date.month, dt.date.date,
                 dt.time.hours, dt.time.minutes);
    }
}

int readBatteryMv() {
    if (!adcUnit) return -1;
    int sum = 0, count = 0;
    for (int i = 0; i < 4; ++i) {
        int raw = 0;
        if (adc_oneshot_read(adcUnit, batChannel, &raw) == ESP_OK) {
            sum += raw;
            ++count;
        }
    }
    if (!count) return -1;
    const int avgRaw = sum / count;
    int pinMv = 0;
    if (adcCali && adc_cali_raw_to_voltage(adcCali, avgRaw, &pinMv) == ESP_OK) {
        return pinMv * 2;
    }
    // Uncalibrated fallback matching M5PaperS3-UserDemo (1:1 divider, 3.5V FS).
    return (avgRaw * 3500 / 4096) * 2;
}

int mvToPercent(int mv) {
    if (mv <= 0) return -1;
    static constexpr int table[][2] = {
        {3300, 0}, {3550, 10}, {3680, 25}, {3780, 50},
        {3900, 75}, {4040, 90}, {4150, 100},
    };
    if (mv <= table[0][0]) return 0;
    constexpr size_t n = sizeof(table) / sizeof(table[0]);
    if (mv >= table[n - 1][0]) return 100;
    for (size_t i = 1; i < n; ++i) {
        if (mv <= table[i][0]) {
            const int v0 = table[i - 1][0], p0 = table[i - 1][1];
            const int v1 = table[i][0], p1 = table[i][1];
            return p0 + (mv - v0) * (p1 - p0) / (v1 - v0);
        }
    }
    return 100;
}
}

void begin(bool wifiInitiallyEnabled) {
    wifiOn = wifiInitiallyEnabled;

    // Local timezone UTC+8 (Asia/Shanghai) for wall-clock display.
    setenv("TZ", "CST-8", 1);
    tzset();

    gpio_reset_pin(chgStatePin);
    gpio_set_direction(chgStatePin, GPIO_MODE_INPUT);
    gpio_reset_pin(usbDetectPin);
    gpio_set_direction(usbDetectPin, GPIO_MODE_INPUT);

    // Initialize ADC1 channel 2 (GPIO3) for battery voltage measurement.
    adc_oneshot_unit_init_cfg_t unitCfg{};
    unitCfg.unit_id = ADC_UNIT_1;
    if (adc_oneshot_new_unit(&unitCfg, &adcUnit) == ESP_OK) {
        adc_oneshot_chan_cfg_t chCfg{};
        chCfg.atten = ADC_ATTEN_DB_12;
        chCfg.bitwidth = ADC_BITWIDTH_DEFAULT;
        if (adc_oneshot_config_channel(adcUnit, batChannel, &chCfg) == ESP_OK) {
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
            adc_cali_curve_fitting_config_t caliCfg{};
            caliCfg.unit_id = ADC_UNIT_1;
            caliCfg.chan = batChannel;
            caliCfg.atten = ADC_ATTEN_DB_12;
            caliCfg.bitwidth = ADC_BITWIDTH_DEFAULT;
            if (adc_cali_create_scheme_curve_fitting(&caliCfg, &adcCali) != ESP_OK) {
                adcCali = nullptr;
            }
#endif
        } else {
            adc_oneshot_del_unit(adcUnit);
            adcUnit = nullptr;
        }
    }

    // BM8563 RTC sits on the internal I2C bus (GPIO41/42) already configured by touch/IMU.
    m5::In_I2C.setPort(I2C_NUM_1, GPIO_NUM_41, GPIO_NUM_42);
    rtcReady = rtc.begin(&m5::In_I2C, m5::board_t::board_M5PaperS3);
    if (rtcReady) {
        seedClockFromRtc();
    } else {
        ESP_LOGW(tag, "BM8563 RTC not found");
    }

    if (wifiOn) startSntp();
}

bool setWifiEnabled(bool enabled) {
    if (enabled == wifiOn) return true;
    const esp_err_t err = enabled ? eh_manage_wifi() : eh_wifi_set_managed(false);
    if (err != ESP_OK) {
        ESP_LOGW(tag, "Wi-Fi %s failed: 0x%x", enabled ? "enable" : "disable",
                 static_cast<unsigned>(err));
        return false;
    }
    wifiOn = enabled;
    if (wifiOn) startSntp();
    ESP_LOGI(tag, "Wi-Fi %s", wifiOn ? "enabled" : "disabled");
    return true;
}

bool wifiEnabled() {
    return wifiOn;
}

bool usbConnected() {
    return gpio_get_level(usbDetectPin) == 1;
}

void syncRtcIfPending() {
    if (!rtcReady || !rtcSyncPending.exchange(false, std::memory_order_acq_rel)) return;
    time_t now = 0;
    time(&now);
    struct tm local{};
    if (!localtime_r(&now, &local) || local.tm_year + 1900 < 2024) return;
    rtc.setDateTime(&local);
    ESP_LOGI(tag, "Synced time %04d-%02d-%02d %02d:%02d to BM8563",
             local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
             local.tm_hour, local.tm_min);
}

Snapshot read() {
    Snapshot snap{};
    std::strcpy(snap.timeText, "--:--");
    time_t now = 0;
    time(&now);
    struct tm local{};
    if (localtime_r(&now, &local) && local.tm_year + 1900 >= 2024) {
        snap.timeValid = true;
        std::snprintf(snap.timeText, sizeof(snap.timeText), "%02d:%02d",
                      local.tm_hour, local.tm_min);
    }

    snap.wifiEnabled = wifiOn;
    if (wifiOn) {
        wifi_ap_record_t ap{};
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
            esp_netif_ip_info_t ip{};
            if (netif && esp_netif_get_ip_info(netif, &ip) == ESP_OK && ip.ip.addr != 0) {
                snap.wifiConnected = true;
                snap.wifiRssi = ap.rssi;
            }
        }
    }

    snap.usbConnected = usbConnected();
    snap.charging = snap.usbConnected && (gpio_get_level(chgStatePin) == 0);
    snap.batteryMv = readBatteryMv();
    snap.batteryPct = mvToPercent(snap.batteryMv);
    return snap;
}
}
