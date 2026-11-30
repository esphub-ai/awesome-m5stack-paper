#pragma once
#include <M5GFX.h>
#include <cstdint>
#include <string>
#include <utility>

enum class TfCardStatus : uint8_t { NoCard, Mounted, MountFailed };
struct TfCardInfo {
    TfCardStatus status = TfCardStatus::NoCard;
    std::string type, brand, message;
    uint64_t capacity_bytes = 0;
};
struct TfBenchmarkResult {
    bool success = false;
    float write_mb_s = 0, read_mb_s = 0;
    std::string message;
};

// Only physical inputs are scripted. M5GFX renders the actual application to a sprite.
struct Hal {
    struct Canvas : M5Canvas { void setEpdMode(m5gfx::epd_mode_t) {} } display;
    uint32_t now = 0;
    bool a = false, b = false;
    TfCardInfo card;
    void delay(uint32_t ms) { now += ms; }
    uint32_t millis() const { return now; }
    int16_t getBatteryVoltageMv() const { return 3860; }
    bool isButtonInteractionActive() const { return false; }
    bool isFullRedrawRequested() const { return false; }
    bool wasButtonAClicked() { return std::exchange(a, false); }
    bool wasButtonBClicked() { return std::exchange(b, false); }
    const TfCardInfo& updateTfCard(bool) const { return card; }
    const TfCardInfo& getTfCardInfo() const { return card; }
    TfBenchmarkResult benchmarkTfCard() const { return {true, 3.25f, 8.50f, {}}; }
    void requestRefresh(int, int, int, int, m5gfx::epd_mode_t = m5gfx::epd_mode_t::epd_text) {}
};
inline Hal& GetHAL() { static Hal hal; return hal; }
struct DisplayGuard { explicit DisplayGuard(Hal&) {} };
