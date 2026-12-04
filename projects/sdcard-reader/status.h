#pragma once

#include <cstdint>

namespace status {
struct Snapshot {
    char timeText[8];   // "HH:MM" or "--:--"
    bool timeValid;
    bool wifiEnabled;
    bool wifiConnected;
    int8_t wifiRssi;
    int batteryPct;     // 0..100, or -1 if unavailable
    int batteryMv;
    bool usbConnected;
    bool charging;
};

// Initialize PaperS3 battery ADC, USB/charge detect pins, BM8563 RTC, and SNTP sync.
// Call after eh_agent_start() and after I2C_NUM_1 (GPIO41/42) is initialized.
void begin(bool wifiInitiallyEnabled);

// Enable or disable SDK-managed Wi-Fi cleanly.
bool setWifiEnabled(bool enabled);
bool wifiEnabled();

// Check whether USB power is present (GPIO5 USB_DET).
bool usbConnected();

// Flush any pending SNTP->BM8563 RTC write on the UI/I2C1 task.
void syncRtcIfPending();

// Sample current time, Wi-Fi state, and battery/charging status.
Snapshot read();
}
