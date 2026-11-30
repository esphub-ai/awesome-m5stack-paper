#pragma once
#include "esp_event.h"
#include <cstring>
#include <cstdint>
constexpr int WIFI_SCAN_TYPE_ACTIVE = 0;
struct wifi_scan_config_t { bool show_hidden; int scan_type; struct { struct { int min, max; } active; } scan_time; };
struct wifi_event_sta_scan_done_t { uint32_t status = 0; };
struct wifi_ap_record_t { unsigned char ssid[33]; int8_t rssi; };
inline int esp_wifi_scan_start(wifi_scan_config_t*, bool) { return 0; }
inline void complete_scan() {
    wifi_event_sta_scan_done_t done;
    scan_handler(scan_arg, WIFI_EVENT, WIFI_EVENT_SCAN_DONE, &done);
}
inline int esp_wifi_clear_ap_list() { return 0; }
inline int esp_wifi_scan_get_ap_num(uint16_t *n) { *n = 3; return 0; }
inline int esp_wifi_scan_get_ap_records(uint16_t *n, wifi_ap_record_t *out) {
    const wifi_ap_record_t fixtures[] = {{"Sim-Lab", -42}, {"Sim-Guest", -71}, {"Sim-Workshop", -58}};
    std::memcpy(out, fixtures, *n * sizeof(*out));
    return 0;
}
