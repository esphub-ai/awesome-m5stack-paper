#include <M5GFX.h>
#include "lgfx/v1/touch/Touch_GT911.hpp"
#include "epdiy.h"
#include "driver/gpio.h"
#include "papers3_refresh.h"
#include "eh_agent.h"
#include "driver/sdspi_host.h"
#include "esp_vfs_fat.h"
#include <dirent.h>
#include <cmath>
#include <cstring>
#include <sys/stat.h>
#include "nvs.h"
#include "mbedtls/sha256.h"
#include "esp_log.h"
#include <strings.h>
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace {
constexpr int width = 540, height = 960, margin = 24, row = 38;
constexpr int shelfTop = 70, shelfRow = 64;
extern const uint8_t font[] asm("_binary_glyphs_bin_start");
sdmmc_card_t *card;
bool busReady;
FILE *book;
std::vector<std::string> files;
enum class View { shelf, reading, error };
enum class Issue { card, empty, file };
View view = View::shelf;
Issue issue;
std::string directory = "/sd", path;
struct LegacyProgress {
    char path[1024];
    uint32_t page;
    long offset;
    int64_t size, modified;
};
struct Bookmark {
    uint32_t page;
    long offset;
    int64_t size, modified;
};
char bookmarkKey[16];
struct stat fileInfo{};
nvs_handle_t store;
size_t basePage;
size_t shelfPage, page;
std::vector<long> offsets;
bool hasNext;
unsigned turnsSinceClean;
uint8_t *paper;
lgfx::Touch_GT911 touchPanel;

bool mountCard() {
    if (card) return true;
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    auto port = static_cast<spi_host_device_t>(host.slot);
    if (!busReady) {
        spi_bus_config_t bus{};
        bus.mosi_io_num = 38;
        bus.miso_io_num = 40;
        bus.sclk_io_num = 39;
        bus.quadwp_io_num = bus.quadhd_io_num = -1;
        busReady = spi_bus_initialize(port, &bus, SDSPI_DEFAULT_DMA) == ESP_OK;
        if (!busReady) return false;
    }
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = port;
    slot.gpio_cs = GPIO_NUM_47;
    esp_vfs_fat_sdmmc_mount_config_t config{};
    config.max_files = 4;
    return esp_vfs_fat_sdspi_mount("/sd", &host, &slot, &config, &card) == ESP_OK;
}

// Each sorted record holds a BMP code point, advance, and a packed 24x30 glyph.
const uint8_t *glyph(unsigned code) {
    constexpr size_t stride = 363;
    unsigned count = font[0] | (font[1] << 8);
    const uint8_t *base = font + 4;
    unsigned lo = 0, hi = count;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        auto p = base + mid * stride;
        if ((p[0] | (unsigned(p[1]) << 8)) < code) lo = mid + 1;
        else hi = mid;
    }
    auto p = base + lo * stride;
    if (lo < count && (p[0] | (unsigned(p[1]) << 8)) == code) return p;
    return glyph(0x25a1);
}

template<class Read, class Undo>
int readChar(Read read, Undo undo) {
    int c = read();
    if (c < 128) return c;
    int tails = c >= 0xf0 && c <= 0xf4 ? 3 : c >= 0xe0 && c < 0xf0 ? 2 :
                c >= 0xc2 && c < 0xe0 ? 1 : 0;
    if (!tails) return 0xfffd;
    unsigned code = c & (0x7f >> (tails + 1));
    for (int i = 0; i < tails; ++i) {
        c = read();
        if (c < 0 || (c & 0xc0) != 0x80) {
            if (c >= 0) undo(c);
            return 0xfffd;
        }
        code = (code << 6) | (c & 63);
    }
    return code;
}

void drawGlyph(int x, int y, const uint8_t *g, bool reading = false) {
    for (int j = 0; j < 30; ++j) {
        for (int i = 0; i < 24; ++i) {
            unsigned packed = g[3 + j * 12 + i / 2];
            unsigned level = (i & 1) ? packed & 15 : packed >> 4;
            constexpr uint8_t normalGray[] = {0,0,1,2,3,4,5,6,7,8,9,9,15,15,15,15};
            if (reading) level = normalGray[level];
            if (level < 15) epd_draw_pixel(x+i, y+j, level << 4, paper);
        }
    }
}

void label(const std::string &s, int x, int y) {
    size_t at = 0;
    while (at < s.size()) {
        auto g = glyph(readChar([&] { return at < s.size() ? int(uint8_t(s[at++])) : EOF; },
                                [&](int) { --at; }));
        if (x + g[2] > width - margin) break;
        drawGlyph(x, y, g);
        x += g[2];
    }
}

void beginPage() {
    std::memset(paper, 0xff, width * height / 2);
}

void centered(const std::string &text, int y) {
    int w = 0;
    size_t at = 0;
    while (at < text.size())
        w += glyph(readChar([&] { return at < text.size() ? int(uint8_t(text[at++])) : EOF; },
                            [&](int) { --at; }))[2];
    label(text, std::max(margin,(width-w)/2), y);
}

void button(const std::string &text, int y) {
    epd_draw_rect({margin, y, width-2*margin, 72}, 0, paper);
    centered(text, y+21);
}

void errorPage(Issue which, papers3::Update update = papers3::Update::normal) {
    issue = which;
    view = View::error;
    beginPage();
    epd_draw_rect({width/2-25, 334, 50, 55}, 0, paper);
    centered("!", 347);
    centered(which == Issue::card ? "无法读取 SD 卡" :
             which == Issue::empty ? "此目录没有 TXT 文件" : "文件读取失败", 426);
    button(which == Issue::empty && directory != "/sd" ? "返回上一级" : "重新读取", 508);
    if (which == Issue::file) button("返回目录", 604);
    papers3::refresh(update);
    papers3::releasePower();
}

constexpr size_t pageRows = (height - 72 - shelfTop) / shelfRow;

void shelf(papers3::Update update = papers3::Update::normal) {
    view = View::shelf;
    beginPage();
    label(directory == "/sd" ? "TXT 目录" : "返回上级  " + directory.substr(4), margin, 20);
    for (size_t i = 0; i < pageRows && shelfPage*pageRows+i < files.size(); ++i) {
        int top = shelfTop+i*shelfRow;
        label(files[shelfPage*pageRows+i], margin, top+12);
        epd_draw_hline(margin,top+shelfRow-1,width-2*margin,0xbb,paper);
    }
    if (shelfPage) label("上一页", margin, height-52);
    if ((shelfPage+1)*pageRows < files.size()) label("下一页", width-105, height-52);
    papers3::refresh(update);
    papers3::releasePower();
}

void scan(size_t requestedPage = 0, papers3::Update update = papers3::Update::normal) {
    files.clear();
    shelfPage = 0;
    DIR *dir = mountCard() ? opendir(directory.c_str()) : nullptr;
    if (!dir) {
        if (card) {
            esp_vfs_fat_sdcard_unmount("/sd", card);
            card = nullptr;
        }
        directory = "/sd";
        errorPage(Issue::card, update);
        return;
    }
    while (auto entry = readdir(dir)) {
        std::string name(entry->d_name);
        if (name.empty() || name[0] == '.') continue;
        if (entry->d_type == DT_DIR) files.push_back(name + "/");
        else if (name.size() > 4 && !strcasecmp(name.c_str()+name.size()-4,".txt"))
            files.push_back(name);
    }
    closedir(dir);
    std::sort(files.begin(),files.end());
    if (files.empty()) {
        errorPage(Issue::empty, update);
        return;
    }
    shelfPage = std::min(requestedPage, (files.size()-1)/pageRows);
    shelf(update);
}

// Layout is shared by painting and lazy reconstruction of earlier page offsets.
long layout(long offset, bool paint) {
    clearerr(book);
    bool ok = fseek(book, offset, SEEK_SET) == 0;
    int x = margin, y = margin;
    while (ok && y+30 <= height-margin) {
        long start = ftell(book);
        int c = readChar([] { return fgetc(book); }, [](int byte) { ungetc(byte, book); });
        if (c == EOF) break;
        if (c == 0xfeff && start == 0) continue;
        if (c == '\r') {
            int next = fgetc(book);
            if (next != EOF && next != '\n') ungetc(next, book);
            c = '\n';
        }
        if (c == '\n') { x = margin; y += row; continue; }
        auto g = glyph(c == '\t' ? ' ' : c);
        int advance = g[2] * (c == '\t' ? 4 : 1);
        if (x + advance > width-margin) {
            x = margin;
            y += row;
            if (y+30 > height-margin) {
                ok = fseek(book, start, SEEK_SET) == 0;
                break;
            }
        }
        if (paint) drawGlyph(x, y, g, true);
        x += advance;
    }
    long end = ftell(book);
    int peek = fgetc(book);
    if (!ok || end < 0 || ferror(book)) return -1;
    return peek == EOF ? 0 : end;
}

Bookmark loadProgress() {
    // NVS limits keys to 15 characters. Derive a stable key from the full FAT path.
    unsigned char digest[32];
    ESP_ERROR_CHECK(mbedtls_sha256(reinterpret_cast<const unsigned char *>(path.data()),
                                   path.size(), digest, 0));
    std::snprintf(bookmarkKey, sizeof(bookmarkKey), "b%02x%02x%02x%02x%02x%02x%02x",
                  digest[0], digest[1], digest[2], digest[3], digest[4], digest[5], digest[6]);
    Bookmark pos{};
    if (!store) return pos;
    size_t n = sizeof(pos);
    if (nvs_get_blob(store, bookmarkKey, &pos, &n) == ESP_OK && n == sizeof(pos)) return pos;
    // Older firmware kept a single bookmark under "last".
    LegacyProgress last{};
    n = sizeof(last);
    if (nvs_get_blob(store, "last", &last, &n) == ESP_OK && n == sizeof(last) &&
        last.path[sizeof(last.path)-1] == 0 && path == last.path)
        return {last.page, last.offset, last.size, last.modified};
    return {};
}

void saveProgress() {
    Bookmark pos{static_cast<uint32_t>(page), offsets[page-basePage],
                 fileInfo.st_size, fileInfo.st_mtime};
    if (!store || nvs_set_blob(store, bookmarkKey, &pos, sizeof(pos)) != ESP_OK ||
        nvs_commit(store) != ESP_OK)
        ESP_LOGW("reader","Unable to persist reading position");
}

bool render(papers3::Update update = papers3::Update::normal) {
    beginPage();
    long next = layout(offsets[page-basePage], true);
    if (next < 0) { errorPage(Issue::file); return false; }
    hasNext = next > 0;
    if (hasNext && offsets.size() == page-basePage+1) offsets.push_back(next);
    // Paired bands finish page turns sooner with the same per-pixel waveform.
    return papers3::refresh(update, papers3::BandTiming::paired);
}

void openBook(const std::string &file) {
    path = file;
    if (book) fclose(book);
    book = fopen(path.c_str(),"rb");
    if (!book || stat(path.c_str(),&fileInfo) != 0) { errorPage(Issue::file); return; }
    const Bookmark saved = loadProgress();
    bool resume = saved.size == fileInfo.st_size &&
                  saved.modified == fileInfo.st_mtime && saved.offset >= 0 &&
                  (saved.offset == 0 || saved.offset < fileInfo.st_size);
    basePage = page = resume ? saved.page : 0;
    offsets.assign(1, resume ? saved.offset : 0);
    view = View::reading;
    turnsSinceClean = 0;
    if (render(papers3::Update::clean)) saveProgress();
}

void goShelf() {
    if (book) { fclose(book); book=nullptr; }
    scan(shelfPage, papers3::Update::clean);
}

void turn(bool forward) {
    if ((forward && !hasNext) || (!forward && !page)) return;
    if (!forward && page == basePage) {
        std::vector<long> earlier{0};
        while (earlier.size() <= basePage) {
            long next = layout(earlier.back(),false);
            if (next <= earlier.back()) { errorPage(Issue::file); return; }
            earlier.push_back(next);
            if ((earlier.size() % 16) == 0) vTaskDelay(1);
        }
        earlier.pop_back();
        earlier.insert(earlier.end(),offsets.begin(),offsets.end());
        offsets.swap(earlier);
        basePage=0;
    }
    const size_t previousPage = page;
    if (forward) ++page; else --page;
    const bool clean = turnsSinceClean == 9;
    const auto sweep = forward ? papers3::Update::bandsAscending : papers3::Update::bandsDescending;
    if (render(clean ? papers3::Update::clean : sweep)) {
        turnsSinceClean = clean ? 0 : turnsSinceClean + 1;
        saveProgress();
    } else {
        page = previousPage;
        hasNext = page-basePage+1 < offsets.size();
    }
}

bool inButton(int x,int y,int top) {
    return x>=margin && x<width-margin && y>=top && y<top+72;
}

void tap(int x,int y) {
    if (view == View::error) {
        if (issue == Issue::file && inButton(x,y,604)) { goShelf(); return; }
        if (!inButton(x,y,508)) return;
        if (issue == Issue::file) { openBook(path); return; }
        if (issue == Issue::empty && directory != "/sd") directory.resize(directory.rfind('/'));
        scan();
    } else if (view == View::reading) {
        turn(x>=width/3);
    } else if (y<shelfTop && directory!="/sd") {
        directory.resize(directory.rfind('/'));
        scan();
    } else if (y>=height-72) {
        if (x<width/2 && shelfPage) --shelfPage;
        if (x>=width/2 && (shelfPage+1)*pageRows<files.size()) ++shelfPage;
        shelf();
    } else if (y>=shelfTop) {
        size_t r=(y-shelfTop)/shelfRow;
        size_t i=shelfPage*pageRows+r;
        if (r>=size_t(pageRows) || i>=files.size()) return;
        std::string file=directory+"/"+files[i];
        if (file.back()=='/') {
            directory=file.substr(0,file.size()-1);
            scan();
        } else openBook(file);
    }
}
}

extern "C" void app_main() {
    ESP_ERROR_CHECK(eh_agent_start());
    ESP_ERROR_CHECK(eh_manage_wifi());
    paper = papers3::initDisplay();
    auto touchConfig = touchPanel.config();
    touchConfig.pin_sda = 41;
    touchConfig.pin_scl = 42;
    touchConfig.pin_int = 48;
    touchConfig.i2c_port = 1;
    touchConfig.freq = 400000;
    touchPanel.config(touchConfig);
    ESP_ERROR_CHECK(touchPanel.init() ? ESP_OK : ESP_FAIL);
    if (nvs_open("sdreader", NVS_READWRITE, &store) != ESP_OK)
        ESP_LOGW("reader", "Unable to open bookmark storage");
    scan();
    // Release panel power after one hour without touch input.
    constexpr TickType_t idleTimeout = pdMS_TO_TICKS(3600000u);
    TickType_t lastContact = xTaskGetTickCount();
    bool tracking=false;
    int sx=0,sy=0,ex=0,ey=0,travel=0;
    for (;;) {
        // The GT911 reports 540x960 portrait coordinates directly on PaperS3.
        lgfx::touch_point_t touch{};
        const bool pressed = touchPanel.getTouchRaw(&touch, 1) > 0;
        const TickType_t now = xTaskGetTickCount();
        if (pressed) lastContact = now;
        else if (now - lastContact > idleTimeout) papers3::releasePower();
        if (!tracking && pressed) {
            sx=ex=touch.x; sy=ey=touch.y; travel=0; tracking=true;
        }
        if (tracking && pressed) {
            ex=touch.x; ey=touch.y;
            travel=std::max(travel,std::max(std::abs(ex-sx),std::abs(ey-sy)));
        }
        if (tracking && !pressed) {
            tracking=false;
            if (view == View::reading && sy-ey >= 54 && sy-ey > std::abs(ex-sx)) goShelf();
            else if (travel<=20) tap(ex,ey);
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
