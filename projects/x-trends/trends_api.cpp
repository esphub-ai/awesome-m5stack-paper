#include "trends_api.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"

static const char* TAG = "trends_api";

namespace {

constexpr size_t kMaxHttpBytes = 128 * 1024;
constexpr size_t kMaxTrends = 36;

struct HttpBuf {
    char* data = nullptr;
    size_t len = 0;
    size_t cap = 0;
    bool truncated = false;
    std::string updated_utc;
};

// Parse "Mon, 30 Nov 2026 02:49:32 GMT" -> "02:49 UTC"
std::string parse_utc_hhmm(const char* s) {
    if (!s) return {};
    char dow[16] = {}, mon[16] = {};
    int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
    if (sscanf(s, "%15[^,], %d %15s %d %d:%d:%d", dow, &day, mon, &year, &hh, &mm, &ss) != 7) {
        return {};
    }
    char out[48];
    snprintf(out, sizeof(out), "%02d:%02d UTC", hh, mm);
    return out;
}

esp_err_t http_event_handler(esp_http_client_event_t* evt) {
    auto* buf = static_cast<HttpBuf*>(evt->user_data);
    if (!buf) return ESP_OK;

    switch (evt->event_id) {
        case HTTP_EVENT_ON_HEADER:
            if (evt->header_key && evt->header_value && strcasecmp(evt->header_key, "Date") == 0) {
                std::string t = parse_utc_hhmm(evt->header_value);
                if (!t.empty()) buf->updated_utc = std::move(t);
            }
            break;
        case HTTP_EVENT_ON_DATA:
            if (evt->data && evt->data_len > 0 && !buf->truncated) {
                size_t incoming = static_cast<size_t>(evt->data_len);
                if (buf->len + incoming >= kMaxHttpBytes) {
                    incoming = (buf->len < kMaxHttpBytes - 1) ? (kMaxHttpBytes - 1 - buf->len) : 0;
                    buf->truncated = true;
                }
                if (incoming > 0) {
                    if (buf->len + incoming + 1 > buf->cap) {
                        size_t new_cap = std::max(buf->cap * 2, buf->len + incoming + 4096);
                        if (new_cap > kMaxHttpBytes) new_cap = kMaxHttpBytes;
                        char* next = static_cast<char*>(
                            heap_caps_realloc(buf->data, new_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                        if (!next) {
                            next = static_cast<char*>(realloc(buf->data, new_cap));
                        }
                        if (!next) {
                            buf->truncated = true;
                            return ESP_OK;
                        }
                        buf->data = next;
                        buf->cap = new_cap;
                    }
                    memcpy(buf->data + buf->len, evt->data, incoming);
                    buf->len += incoming;
                    buf->data[buf->len] = '\0';
                }
            }
            break;
        default:
            break;
    }
    return ESP_OK;
}

void append_latin_ascii(std::string& out, uint32_t cp) {
    if (cp >= 0x20 && cp <= 0x7E) {
        out.push_back(static_cast<char>(cp));
        return;
    }
    // Common accented Latin transliterations (e.g. España -> Espana, Québec -> Quebec)
    if (cp == 0x00F1) { out.push_back('n'); return; }
    if (cp == 0x00D1) { out.push_back('N'); return; }
    if (cp == 0x00E7) { out.push_back('c'); return; }
    if (cp == 0x00C7) { out.push_back('C'); return; }
    if ((cp >= 0x00E0 && cp <= 0x00E5)) { out.push_back('a'); return; }
    if ((cp >= 0x00C0 && cp <= 0x00C5)) { out.push_back('A'); return; }
    if ((cp >= 0x00E8 && cp <= 0x00EB)) { out.push_back('e'); return; }
    if ((cp >= 0x00C8 && cp <= 0x00CB)) { out.push_back('E'); return; }
    if ((cp >= 0x00EC && cp <= 0x00EF)) { out.push_back('i'); return; }
    if ((cp >= 0x00CC && cp <= 0x00CF)) { out.push_back('I'); return; }
    if ((cp >= 0x00F2 && cp <= 0x00F6)) { out.push_back('o'); return; }
    if ((cp >= 0x00D2 && cp <= 0x00D6)) { out.push_back('O'); return; }
    if ((cp >= 0x00F9 && cp <= 0x00FC)) { out.push_back('u'); return; }
    if ((cp >= 0x00D9 && cp <= 0x00DC)) { out.push_back('U'); return; }
    if (cp == 0x2018 || cp == 0x2019) { out.push_back('\''); return; }
    if (cp == 0x201C || cp == 0x201D) { out.push_back('"'); return; }
    if (cp == 0x2013 || cp == 0x2014) { out.push_back('-'); return; }
    if (cp == 0x00A0) { out.push_back(' '); return; }
}

std::string decode_clean_text(const std::string& raw) {
    // First decode HTML entities, then normalize UTF-8 to clean ASCII for FreeSans
    std::string unesc;
    unesc.reserve(raw.size());
    for (size_t i = 0; i < raw.size();) {
        if (raw[i] == '&') {
            size_t semi = raw.find(';', i + 1);
            if (semi != std::string::npos && semi - i <= 10) {
                std::string ent = raw.substr(i + 1, semi - i - 1);
                if (ent == "amp") unesc.push_back('&');
                else if (ent == "lt") unesc.push_back('<');
                else if (ent == "gt") unesc.push_back('>');
                else if (ent == "quot") unesc.push_back('"');
                else if (ent == "apos" || ent == "#39" || ent == "#x27") unesc.push_back('\'');
                else if (ent == "nbsp") unesc.push_back(' ');
                else if (ent.size() >= 2 && ent[0] == '#') {
                    uint32_t cp = (ent[1] == 'x' || ent[1] == 'X')
                        ? static_cast<uint32_t>(strtoul(ent.c_str() + 2, nullptr, 16))
                        : static_cast<uint32_t>(strtoul(ent.c_str() + 1, nullptr, 10));
                    append_latin_ascii(unesc, cp);
                }
                i = semi + 1;
                continue;
            }
        }
        unesc.push_back(raw[i++]);
    }

    std::string out;
    out.reserve(unesc.size());
    size_t i = 0;
    while (i < unesc.size()) {
        unsigned char c = static_cast<unsigned char>(unesc[i]);
        if (c < 0x80) {
            if (c >= 0x20 && c <= 0x7E) out.push_back(static_cast<char>(c));
            ++i;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < unesc.size()) {
            uint32_t cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(unesc[i + 1]) & 0x3F);
            append_latin_ascii(out, cp);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < unesc.size()) {
            uint32_t cp = ((c & 0x0F) << 12) |
                          ((static_cast<unsigned char>(unesc[i + 1]) & 0x3F) << 6) |
                          (static_cast<unsigned char>(unesc[i + 2]) & 0x3F);
            append_latin_ascii(out, cp);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < unesc.size()) {
            i += 4;
        } else {
            ++i;
        }
    }

    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool has_alnum(const std::string& s) {
    for (char c : s) {
        if (isalnum(static_cast<unsigned char>(c))) return true;
    }
    return false;
}

std::vector<SparkPoint> parse_spark_points(const std::string& pts_str) {
    std::vector<SparkPoint> pts;
    const char* p = pts_str.c_str();
    while (*p) {
        while (*p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
        if (!*p) break;
        char* end1 = nullptr;
        long x = strtol(p, &end1, 10);
        if (end1 == p || *end1 != ',') break;
        char* end2 = nullptr;
        long y = strtol(end1 + 1, &end2, 10);
        if (end2 == end1 + 1) break;
        pts.push_back({
            static_cast<int>(std::max(0L, std::min(140L, x))),
            static_cast<int>(std::max(0L, std::min(50L, y))),
        });
        p = end2;
    }
    return pts;
}

TrendMomentum compute_momentum(const std::vector<SparkPoint>& pts) {
    if (pts.size() <= 2) {
        return TrendMomentum::NEW_ENTRY;
    }
    const SparkPoint& prev = pts[pts.size() - 2];
    const SparkPoint& cur = pts[pts.size() - 1];
    if (pts.size() == 3 && pts[0].y >= 49) {
        return TrendMomentum::NEW_ENTRY;
    }
    if (cur.y + 2 < prev.y) {
        return TrendMomentum::RISING;
    }
    if (cur.y > prev.y + 2) {
        return TrendMomentum::FALLING;
    }
    return TrendMomentum::STEADY;
}

std::string build_x_search_url(const std::string& href) {
    // href looks like "/united-states/trend/Sam%20Darnold/" or "/trend/%23FTTB/"
    size_t pos = href.find("/trend/");
    if (pos == std::string::npos) return "https://x.com/explore/tabs/trending";
    std::string q = href.substr(pos + 7);
    while (!q.empty() && q.back() == '/') q.pop_back();
    if (q.empty()) return "https://x.com/explore/tabs/trending";
    return "https://x.com/search?q=" + q;
}

}  // namespace

bool trends_fetch(TrendRegion region,
                  std::vector<XTrend>& trends_out,
                  std::string& updated_utc_out,
                  std::string& err_out) {
    const char* url = region_url(region);
    HttpBuf buf;

    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.method = HTTP_METHOD_GET;
    cfg.timeout_ms = 15000;
    cfg.buffer_size = 4096;
    cfg.buffer_size_tx = 1024;
    cfg.event_handler = http_event_handler;
    cfg.user_data = &buf;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        err_out = "HTTP init failed";
        return false;
    }

    esp_http_client_set_header(client, "Accept", "text/html");
    esp_http_client_set_header(client, "Accept-Encoding", "identity");
    esp_http_client_set_header(client, "User-Agent", "Mozilla/5.0 (compatible; PaperS3-XTrends/1.0)");

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        free(buf.data);
        ESP_LOGW(TAG, "GET %s failed: %s", url, esp_err_to_name(err));
        err_out = std::string("Network error: ") + esp_err_to_name(err);
        return false;
    }
    if (status != 200 || !buf.data || buf.len == 0) {
        free(buf.data);
        char msg[48];
        snprintf(msg, sizeof(msg), "HTTP status %d", status);
        err_out = msg;
        return false;
    }

    if (!buf.updated_utc.empty()) {
        updated_utc_out = buf.updated_utc;
    }

    const std::string html(buf.data, buf.len);
    free(buf.data);

    trends_out.clear();
    size_t pos = 0;
    int last_rank = 0;

    while (trends_out.size() < kMaxTrends) {
        size_t th = html.find("<th scope=\"row\" class=\"pos\">", pos);
        if (th == std::string::npos) break;
        size_t th_end = html.find("</th>", th);
        if (th_end == std::string::npos) break;

        int rank = atoi(html.c_str() + th + 28);
        // Table 0 (1..15) + Table 1 (16..50) are monotonically increasing; stop when Table 2 resets to 1
        if (rank <= last_rank && last_rank > 0) {
            break;
        }
        last_rank = rank;

        size_t tr_end = html.find("</tr>", th_end);
        if (tr_end == std::string::npos) break;
        pos = tr_end + 5;

        // Locate <td class="main"> ... <a ... href="...">NAME</a> ... </td>
        size_t td_main = html.find("<td class=\"main\">", th_end);
        if (td_main == std::string::npos || td_main > tr_end) continue;
        size_t td_main_end = html.find("</td>", td_main);
        if (td_main_end == std::string::npos || td_main_end > tr_end) continue;

        size_t href_pos = html.find("href=\"", td_main);
        if (href_pos == std::string::npos || href_pos > td_main_end) continue;
        size_t href_end = html.find('"', href_pos + 6);
        if (href_end == std::string::npos || href_end > td_main_end) continue;
        std::string href = html.substr(href_pos + 6, href_end - (href_pos + 6));

        size_t a_gt = html.find('>', href_end);
        size_t a_end = (a_gt != std::string::npos) ? html.find("</a>", a_gt) : std::string::npos;
        if (a_gt == std::string::npos || a_end == std::string::npos || a_end > td_main_end) continue;
        std::string raw_name = html.substr(a_gt + 1, a_end - (a_gt + 1));
        std::string clean_name = decode_clean_text(raw_name);
        if (!has_alnum(clean_name)) {
            continue;  // Skip purely non-Latin topics that cannot render in FreeSans
        }

        // Optional tweet volume inside <span class="small text-muted">...</span>
        std::string vol = "Trending";
        size_t muted = html.find("text-muted\">", a_end);
        if (muted != std::string::npos && muted < td_main_end) {
            size_t muted_end = html.find("</span>", muted);
            if (muted_end != std::string::npos && muted_end < td_main_end) {
                std::string raw_vol = decode_clean_text(html.substr(muted + 12, muted_end - (muted + 12)));
                if (!raw_vol.empty()) {
                    // Replace "tweets" -> "posts" for modern X terminology
                    size_t tw = raw_vol.find("tweets");
                    if (tw != std::string::npos) {
                        raw_vol.replace(tw, 6, "posts");
                    }
                    vol = std::move(raw_vol);
                }
            }
        }

        // Optional 8-hour sparkline polyline after </g> inside <td class="graph">
        std::vector<SparkPoint> spark;
        size_t td_graph = html.find("<td class=\"graph\">", td_main_end);
        if (td_graph != std::string::npos && td_graph < tr_end) {
            size_t g_end = html.find("</g>", td_graph);
            size_t search_from = (g_end != std::string::npos && g_end < tr_end) ? g_end + 4 : td_graph;
            // Find the last non-empty points="..." before </tr>
            size_t p_cursor = search_from;
            std::string last_pts;
            while (true) {
                size_t pp = html.find("points=\"", p_cursor);
                if (pp == std::string::npos || pp >= tr_end) break;
                size_t pe = html.find('"', pp + 8);
                if (pe == std::string::npos || pe >= tr_end) break;
                if (pe > pp + 8) {
                    last_pts = html.substr(pp + 8, pe - (pp + 8));
                }
                p_cursor = pe + 1;
            }
            if (!last_pts.empty()) {
                spark = parse_spark_points(last_pts);
            }
        }

        XTrend tr;
        tr.rank = rank;
        tr.name = std::move(clean_name);
        tr.volume = std::move(vol);
        tr.x_url = build_x_search_url(href);
        tr.momentum = compute_momentum(spark);
        tr.points = std::move(spark);
        trends_out.push_back(std::move(tr));
    }

    if (trends_out.empty()) {
        err_out = "No trends parsed";
        return false;
    }

    ESP_LOGI(TAG, "Fetched %u X trends for %s (%s)",
             static_cast<unsigned>(trends_out.size()), region_full_name(region), updated_utc_out.c_str());
    return true;
}
