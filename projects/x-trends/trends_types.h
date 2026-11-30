#pragma once

#include <cstdint>
#include <string>
#include <vector>

enum class TrendRegion : int {
    GLOBAL = 0,
    US = 1,
    UK = 2,
    CA = 3,
};

inline const char* region_tab_label(TrendRegion r) {
    switch (r) {
        case TrendRegion::GLOBAL: return "Global";
        case TrendRegion::US:     return "US";
        case TrendRegion::UK:     return "UK";
        case TrendRegion::CA:     return "CA";
        default:                  return "Global";
    }
}

inline const char* region_full_name(TrendRegion r) {
    switch (r) {
        case TrendRegion::GLOBAL: return "Worldwide";
        case TrendRegion::US:     return "United States";
        case TrendRegion::UK:     return "United Kingdom";
        case TrendRegion::CA:     return "Canada";
        default:                  return "Worldwide";
    }
}

inline const char* region_url(TrendRegion r) {
    switch (r) {
        case TrendRegion::GLOBAL: return "https://getdaytrends.com/";
        case TrendRegion::US:     return "https://getdaytrends.com/united-states/";
        case TrendRegion::UK:     return "https://getdaytrends.com/united-kingdom/";
        case TrendRegion::CA:     return "https://getdaytrends.com/canada/";
        default:                  return "https://getdaytrends.com/";
    }
}

enum class TrendMomentum : uint8_t {
    NEW_ENTRY = 0,
    RISING = 1,
    STEADY = 2,
    FALLING = 3,
};

inline const char* momentum_label(TrendMomentum m) {
    switch (m) {
        case TrendMomentum::NEW_ENTRY: return "NEW";
        case TrendMomentum::RISING:    return "UP";
        case TrendMomentum::STEADY:    return "HOLD";
        case TrendMomentum::FALLING:   return "DOWN";
        default:                       return "LIVE";
    }
}

struct SparkPoint {
    int x = 0;  // 0..140 (-7h .. now)
    int y = 50; // 0..50 (rank #1 .. #50)
};

struct XTrend {
    int rank = 0;
    std::string name;
    std::string volume;
    std::string x_url;
    std::vector<SparkPoint> points;
    TrendMomentum momentum = TrendMomentum::STEADY;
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
    std::string updated_utc;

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
