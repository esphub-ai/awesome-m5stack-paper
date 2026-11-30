#include "hn_api.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"

static const char* TAG = "hn_api";

namespace {

constexpr size_t kMaxHttpBytes = 160 * 1024;

struct HttpBuf {
    char* data = nullptr;
    size_t len = 0;
    size_t cap = 0;
    bool truncated = false;
    int64_t date_epoch = 0;
};

int month_from_abbr(const char* m) {
    static const char* kMonths[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    for (int i = 0; i < 12; ++i) {
        if (strncasecmp(m, kMonths[i], 3) == 0) return i + 1;
    }
    return 0;
}

// Convert civil UTC date to unix seconds (Howard Hinnant's algorithm).
int64_t days_from_civil(int y, unsigned m, unsigned d) {
    y -= (m <= 2);
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

// Parse RFC 1123 HTTP Date header: "Mon, 30 Nov 2026 02:20:00 GMT"
int64_t parse_http_date(const char* s) {
    if (!s) return 0;
    char dow[8] = {}, mon[8] = {};
    int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
    if (sscanf(s, "%7[^,], %d %7s %d %d:%d:%d", dow, &day, mon, &year, &hh, &mm, &ss) != 7) {
        return 0;
    }
    int m = month_from_abbr(mon);
    if (m <= 0 || year < 2020 || day < 1 || day > 31) return 0;
    int64_t days = days_from_civil(year, static_cast<unsigned>(m), static_cast<unsigned>(day));
    return days * 86400LL + hh * 3600LL + mm * 60LL + ss;
}

esp_err_t http_event_handler(esp_http_client_event_t* evt) {
    auto* buf = static_cast<HttpBuf*>(evt->user_data);
    if (!buf) return ESP_OK;

    switch (evt->event_id) {
        case HTTP_EVENT_ON_HEADER:
            if (evt->header_key && evt->header_value && strcasecmp(evt->header_key, "Date") == 0) {
                int64_t ep = parse_http_date(evt->header_value);
                if (ep > 0) buf->date_epoch = ep;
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

bool http_get_json(const char* url, HttpBuf& out_buf, std::string& err_out) {
    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.method = HTTP_METHOD_GET;
    cfg.timeout_ms = 15000;
    cfg.buffer_size = 4096;
    cfg.buffer_size_tx = 1024;
    cfg.event_handler = http_event_handler;
    cfg.user_data = &out_buf;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        err_out = "HTTP client init failed";
        return false;
    }

    esp_http_client_set_header(client, "Accept", "application/json");
    esp_http_client_set_header(client, "Accept-Encoding", "identity");
    esp_http_client_set_header(client, "User-Agent", "PaperS3-HN-Reader/1.0");

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "GET %s failed: %s", url, esp_err_to_name(err));
        err_out = std::string("Network error: ") + esp_err_to_name(err);
        return false;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "GET %s HTTP %d", url, status);
        char msg[48];
        snprintf(msg, sizeof(msg), "HTTP status %d", status);
        err_out = msg;
        return false;
    }
    if (!out_buf.data || out_buf.len == 0) {
        err_out = "Empty response";
        return false;
    }
    return true;
}

void append_codepoint_ascii(std::string& out, uint32_t cp) {
    if (cp == 0x2018 || cp == 0x2019 || cp == 0x2032) {
        out.push_back('\'');
    } else if (cp == 0x201C || cp == 0x201D || cp == 0x2033) {
        out.push_back('"');
    } else if (cp == 0x2013 || cp == 0x2014 || cp == 0x2212) {
        out.push_back('-');
    } else if (cp == 0x2026) {
        out += "...";
    } else if (cp == 0x2022) {
        out.push_back('*');
    } else if (cp == 0x20AC) {
        out += "EUR ";
    } else if (cp == 0x00A3) {
        out += "GBP ";
    } else if (cp == 0x00A0) {
        out.push_back(' ');
    } else if (cp >= 0x20 && cp <= 0x7E) {
        out.push_back(static_cast<char>(cp));
    } else if (cp == '\n' || cp == '\t') {
        out.push_back(cp == '\t' ? ' ' : '\n');
    }
}

// Convert UTF-8 punctuation to clean ASCII so built-in FreeSans renders cleanly.
std::string sanitize_utf8_ascii(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    size_t i = 0;
    while (i < in.size()) {
        unsigned char c = static_cast<unsigned char>(in[i]);
        if (c < 0x80) {
            if (c == '\r') {
                ++i;
                continue;
            }
            if (c >= 0x20 || c == '\n') {
                out.push_back(static_cast<char>(c));
            } else if (c == '\t') {
                out.push_back(' ');
            }
            ++i;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < in.size()) {
            uint32_t cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(in[i + 1]) & 0x3F);
            append_codepoint_ascii(out, cp);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < in.size()) {
            uint32_t cp = ((c & 0x0F) << 12) |
                          ((static_cast<unsigned char>(in[i + 1]) & 0x3F) << 6) |
                          (static_cast<unsigned char>(in[i + 2]) & 0x3F);
            append_codepoint_ascii(out, cp);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < in.size()) {
            i += 4;
        } else {
            ++i;
        }
    }
    return out;
}

// Strip HTML tags (<p>, <a ...>, <i>, etc.) and decode HTML entities into clean prose.
std::string decode_hn_html(const char* raw) {
    if (!raw || !*raw) return {};
    std::string s = sanitize_utf8_ascii(raw);
    std::string out;
    out.reserve(s.size());

    size_t i = 0;
    while (i < s.size()) {
        if (s[i] == '<') {
            size_t close = s.find('>', i + 1);
            if (close == std::string::npos) {
                break;
            }
            std::string tag = s.substr(i + 1, close - i - 1);
            std::string lower;
            for (char ch : tag) {
                if (ch == ' ' || ch == '\t' || ch == '/') {
                    if (!lower.empty()) break;
                    continue;
                }
                lower.push_back(static_cast<char>(tolower(static_cast<unsigned char>(ch))));
            }
            if (lower == "p" || lower == "br" || lower == "pre") {
                if (!out.empty() && out.back() != '\n') {
                    out.push_back('\n');
                }
                if (lower == "p" && out.size() >= 1 && !(out.size() >= 2 && out[out.size() - 2] == '\n')) {
                    out.push_back('\n');
                }
            }
            i = close + 1;
        } else if (s[i] == '&') {
            size_t semi = s.find(';', i + 1);
            if (semi != std::string::npos && semi - i <= 10) {
                std::string ent = s.substr(i + 1, semi - i - 1);
                if (ent == "amp") {
                    out.push_back('&');
                } else if (ent == "lt") {
                    out.push_back('<');
                } else if (ent == "gt") {
                    out.push_back('>');
                } else if (ent == "quot") {
                    out.push_back('"');
                } else if (ent == "apos") {
                    out.push_back('\'');
                } else if (ent == "nbsp") {
                    out.push_back(' ');
                } else if (ent.size() >= 2 && ent[0] == '#') {
                    uint32_t cp = 0;
                    if (ent[1] == 'x' || ent[1] == 'X') {
                        cp = static_cast<uint32_t>(strtoul(ent.c_str() + 2, nullptr, 16));
                    } else {
                        cp = static_cast<uint32_t>(strtoul(ent.c_str() + 1, nullptr, 10));
                    }
                    append_codepoint_ascii(out, cp);
                } else {
                    out.push_back('&');
                    out += ent;
                    out.push_back(';');
                }
                i = semi + 1;
            } else {
                out.push_back(s[i++]);
            }
        } else {
            out.push_back(s[i++]);
        }
    }

    // Trim leading/trailing blank lines.
    while (!out.empty() && (out.front() == '\n' || out.front() == ' ')) out.erase(out.begin());
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return out;
}

std::string extract_domain(const std::string& url) {
    if (url.empty()) return "news.ycombinator.com";
    size_t pos = url.find("://");
    size_t start = (pos == std::string::npos) ? 0 : pos + 3;
    size_t end = url.find('/', start);
    std::string host = (end == std::string::npos) ? url.substr(start) : url.substr(start, end - start);
    if (host.rfind("www.", 0) == 0) {
        host.erase(0, 4);
    }
    return host.empty() ? "news.ycombinator.com" : host;
}

std::string json_str(const cJSON* obj, const char* key) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsString(item) && item->valuestring) {
        return item->valuestring;
    }
    return {};
}

int json_int(const cJSON* obj, const char* key) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsNumber(item)) {
        return item->valueint;
    }
    return 0;
}

int64_t json_i64(const cJSON* obj, const char* key) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsNumber(item)) {
        return static_cast<int64_t>(item->valuedouble);
    }
    return 0;
}

}  // namespace

bool hn_fetch_feed(HnFeed feed, std::vector<HnStory>& stories_out, int64_t& server_epoch_out, std::string& err_out) {
    const char* url = nullptr;
    switch (feed) {
        case HnFeed::TOP:
            url = "https://hn.algolia.com/api/v1/search?tags=front_page&hitsPerPage=24&attributesToRetrieve=title,url,author,points,num_comments,objectID,created_at_i,story_text";
            break;
        case HnFeed::NEW:
            url = "https://hn.algolia.com/api/v1/search_by_date?tags=story&hitsPerPage=24&attributesToRetrieve=title,url,author,points,num_comments,objectID,created_at_i,story_text";
            break;
        case HnFeed::SHOW:
            url = "https://hn.algolia.com/api/v1/search?tags=show_hn&hitsPerPage=24&attributesToRetrieve=title,url,author,points,num_comments,objectID,created_at_i,story_text";
            break;
        case HnFeed::ASK:
            url = "https://hn.algolia.com/api/v1/search?tags=ask_hn&hitsPerPage=24&attributesToRetrieve=title,url,author,points,num_comments,objectID,created_at_i,story_text";
            break;
    }

    HttpBuf buf;
    bool ok = http_get_json(url, buf, err_out);
    if (!ok) {
        free(buf.data);
        return false;
    }
    if (buf.date_epoch > 0) {
        server_epoch_out = buf.date_epoch;
    }

    cJSON* root = cJSON_ParseWithLength(buf.data, buf.len);
    free(buf.data);
    if (!root) {
        err_out = "JSON parse error";
        return false;
    }

    const cJSON* hits = cJSON_GetObjectItemCaseSensitive(root, "hits");
    if (!cJSON_IsArray(hits)) {
        cJSON_Delete(root);
        err_out = "Unexpected API format";
        return false;
    }

    stories_out.clear();
    const cJSON* hit = nullptr;
    cJSON_ArrayForEach(hit, hits) {
        std::string title = sanitize_utf8_ascii(json_str(hit, "title"));
        if (title.empty()) continue;

        HnStory st;
        st.object_id = json_str(hit, "objectID");
        st.title = std::move(title);
        st.url = sanitize_utf8_ascii(json_str(hit, "url"));
        st.domain = extract_domain(st.url);
        st.author = sanitize_utf8_ascii(json_str(hit, "author"));
        std::string raw_text = json_str(hit, "story_text");
        if (!raw_text.empty()) {
            st.story_text = decode_hn_html(raw_text.c_str());
        }
        st.points = json_int(hit, "points");
        st.num_comments = json_int(hit, "num_comments");
        st.created_at_i = json_i64(hit, "created_at_i");
        stories_out.push_back(std::move(st));
    }

    cJSON_Delete(root);
    ESP_LOGI(TAG, "Fetched %u stories for %s", static_cast<unsigned>(stories_out.size()), hn_feed_name(feed));
    return true;
}

bool hn_fetch_comments(const std::string& object_id, std::vector<HnComment>& comments_out, int64_t& server_epoch_out, std::string& err_out) {
    char url[256];
    snprintf(url, sizeof(url),
             "https://hn.algolia.com/api/v1/search?tags=comment,story_%s&hitsPerPage=16&attributesToRetrieve=author,comment_text,created_at_i",
             object_id.c_str());

    HttpBuf buf;
    bool ok = http_get_json(url, buf, err_out);
    if (!ok) {
        free(buf.data);
        return false;
    }
    if (buf.date_epoch > 0) {
        server_epoch_out = buf.date_epoch;
    }

    cJSON* root = cJSON_ParseWithLength(buf.data, buf.len);
    free(buf.data);
    if (!root) {
        err_out = "Comments JSON parse error";
        return false;
    }

    const cJSON* hits = cJSON_GetObjectItemCaseSensitive(root, "hits");
    if (!cJSON_IsArray(hits)) {
        cJSON_Delete(root);
        err_out = "Unexpected comments format";
        return false;
    }

    comments_out.clear();
    const cJSON* hit = nullptr;
    cJSON_ArrayForEach(hit, hits) {
        std::string raw_text = json_str(hit, "comment_text");
        if (raw_text.empty()) continue;
        HnComment cm;
        cm.author = sanitize_utf8_ascii(json_str(hit, "author"));
        if (cm.author.empty()) cm.author = "anon";
        cm.text = decode_hn_html(raw_text.c_str());
        if (cm.text.empty()) continue;
        if (cm.text.size() > 900) {
            cm.text.resize(897);
            cm.text += "...";
        }
        cm.created_at_i = json_i64(hit, "created_at_i");
        comments_out.push_back(std::move(cm));
    }

    cJSON_Delete(root);
    ESP_LOGI(TAG, "Fetched %u comments for story %s", static_cast<unsigned>(comments_out.size()), object_id.c_str());
    return true;
}

std::string hn_format_age(int64_t created_at_i, int64_t now_epoch) {
    if (created_at_i <= 0 || now_epoch <= 0 || now_epoch < created_at_i) {
        return "";
    }
    int64_t diff = now_epoch - created_at_i;
    char buf[24];
    if (diff < 60) {
        snprintf(buf, sizeof(buf), "now");
    } else if (diff < 3600) {
        snprintf(buf, sizeof(buf), "%lldm", static_cast<long long>(diff / 60));
    } else if (diff < 86400) {
        snprintf(buf, sizeof(buf), "%lldh", static_cast<long long>(diff / 3600));
    } else {
        snprintf(buf, sizeof(buf), "%lldd", static_cast<long long>(diff / 86400));
    }
    return buf;
}
