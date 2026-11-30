// SPDX-License-Identifier: MIT
#include "app_battery.h"
#include "esp_wifi.h"
#include "app_tf_card.h"
#include "app_wifi_scan.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

static void save(const char* name) {
    auto& screen = GetHAL().display;
    std::ofstream out(name, std::ios::binary);
    out << "P5\n" << screen.width() << " " << screen.height() << "\n255\n";
    for (int y = 0; y < screen.height(); ++y)
        for (int x = 0; x < screen.width(); ++x)
            out.put(static_cast<char>(screen.readPixelRGB(x, y).R8()));
}

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    auto& hal = GetHAL();
    hal.display.setColorDepth(16);
    if (!hal.display.createSprite(540, 960)) return 2;
    std::ifstream bg(argv[1], std::ios::binary);
    std::vector<uint8_t> png(std::istreambuf_iterator<char>(bg), {});
    if (!hal.display.drawPng(png.data(), png.size(), 0, 0)) return 3;
    AppBattery battery;
    AppTfCard card;
    AppWifiScan wifi;
    battery.onCreate();
    card.onCreate();
    wifi.onCreate();
    save("factory-dashboard.pgm");
    complete_scan();
    wifi.onRunning();
    hal.a = true;
    wifi.onRunning();
    complete_scan();
    wifi.onRunning();
    save("wifi-scan.pgm");
    hal.card = {TfCardStatus::Mounted, "SDHC", "Simulated SD", "", 16ULL << 30};
    hal.b = true;
    card.onRunning();
    card.onRunning();
    save("storage-test.pgm");
}
