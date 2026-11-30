#pragma once

#include <cstdint>
#include <string>
#include <vector>

enum class HnFeed : int {
    TOP = 0,
    NEW = 1,
    SHOW = 2,
    ASK = 3,
};

inline const char* hn_feed_name(HnFeed feed) {
    switch (feed) {
        case HnFeed::TOP:  return "Top";
        case HnFeed::NEW:  return "New";
        case HnFeed::SHOW: return "Show";
        case HnFeed::ASK:  return "Ask";
        default:           return "Top";
    }
}

struct HnStory {
    std::string object_id;
    std::string title;
    std::string url;
    std::string domain;
    std::string author;
    std::string story_text;
    int points = 0;
    int num_comments = 0;
    int64_t created_at_i = 0;
};

struct HnComment {
    std::string author;
    std::string text;
    int64_t created_at_i = 0;
};

struct StatusInfo {
    bool wifi_connected = false;
    std::string wifi_ssid;
    int wifi_rssi = -100;
    bool esphub_connected = false;
    int battery_pct = -1;
    int battery_mv = 0;
    bool charging = false;
    bool usb_connected = false;
    int64_t server_epoch = 0;

    int wifi_bars() const {
        if (!wifi_connected) return 0;
        if (wifi_rssi >= -60) return 3;
        if (wifi_rssi >= -72) return 2;
        if (wifi_rssi >= -85) return 1;
        return 1;
    }

    bool visually_equal(const StatusInfo& o) const {
        return wifi_connected == o.wifi_connected &&
               wifi_ssid == o.wifi_ssid &&
               wifi_bars() == o.wifi_bars() &&
               esphub_connected == o.esphub_connected &&
               battery_pct == o.battery_pct &&
               charging == o.charging &&
               usb_connected == o.usb_connected;
    }
};
