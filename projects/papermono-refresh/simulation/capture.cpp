// SPDX-License-Identifier: MIT
// Host transport for the SSD1677. Capture the upstream driver's own bitplanes.
#include <cstdio>
#include <cstdlib>
#include "EDP_OTP_LUT_demo.cpp"

namespace edp_spi {
bool begin() { return true; }
bool begin_write() { return true; }
bool end_write() { return true; }
bool wait_ready(uint32_t) { return true; }
void hardware_reset() {}
void write_command(uint8_t) {}
void write_data(const uint8_t*, size_t, bool) {}
void write_register(uint8_t, std::initializer_list<uint8_t>) {}
void write_u16(uint16_t) {}
}

static void capture(const char* name, bool gray)
{
    FILE* out = std::fopen(name, "wb");
    if (!out) std::exit(1);
    std::fprintf(out, "P5\n%u %u\n255\n", DISPLAY_HEIGHT, DISPLAY_WIDTH);
    for (int x = 0; x < DISPLAY_WIDTH; ++x) {
        for (int y = 0; y < DISPLAY_HEIGHT; ++y) {
            const size_t pos = y * BYTES_PER_ROW + x / 8;
            const unsigned mask = 0x80 >> (x % 8);
            int shade = mono_frame[pos] & mask ? 255 : 0;
            if (gray) {
                const int plane1 = (gray_plane_1[pos] & mask) != 0;
                const int plane2 = (gray_plane_2[pos] & mask) != 0;
                shade = 255 - 85 * plane1 - 170 * plane2;
            }
            std::fputc(shade, out);
        }
    }
    std::fclose(out);
}

int main()
{
    if (!demo_begin()) return 1;
    capture("partial-start.pgm", false);
    for (int touch = 1; touch <= 5; ++touch) {
        if (!demo_next()) return 1;
        if (touch == 3) capture("partial-end.pgm", false);
        if (touch == 4) capture("full-monochrome.pgm", false);
        if (touch == 5) capture("four-gray.pgm", true);
    }
}
