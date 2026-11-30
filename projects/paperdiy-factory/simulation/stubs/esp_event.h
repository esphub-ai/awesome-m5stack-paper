#pragma once
#include <cstdint>
using esp_event_base_t = const char*;
using esp_event_handler_instance_t = void*;
using ScanHandler = void (*)(void*, esp_event_base_t, int32_t, void*);
inline ScanHandler scan_handler;
inline void *scan_arg;
inline const char WIFI_EVENT[] = "wifi";
constexpr int WIFI_EVENT_SCAN_DONE = 1;
inline int esp_event_handler_instance_register(esp_event_base_t, int32_t, ScanHandler handler, void* arg, void**) {
    scan_handler = handler;
    scan_arg = arg;
    return 0;
}
