#pragma once
#include <string>
#include <vector>

struct Repository { std::string name, stars; };

inline std::vector<Repository> ranking(const std::string &html) {
    std::vector<Repository> rows;
    size_t next = 0;
    while (rows.size() < 8) {
        size_t start = html.find("<article", next);
        if (start == html.npos) break;
        size_t end = html.find("</article>",start);
        if (end == html.npos) break;
        next = end + 10;
        std::string row = html.substr(start,end-start);
        size_t suffix = row.find("/stargazers\"");
        if (suffix == row.npos) continue;
        size_t href = row.rfind("href=\"/",suffix);
        if (href == row.npos) continue;
        std::string name = row.substr(href+7,suffix-href-7);
        auto slash = name.find('/');
        if (slash == name.npos || slash == 0 || slash+1 == name.size() || name.find('/',slash+1)!=name.npos) continue;
        std::string stars;
        auto today = row.find(" stars today");
        if (today != row.npos) {
            auto begin = row.find_last_not_of("0123456789,",today-1)+1;
            stars = row.substr(begin,today-begin);
        }
        rows.push_back({name,stars});
    }
    return rows;
}

inline std::vector<Repository> rss_ranking(const std::string &xml, std::string &issue) {
    std::vector<Repository> rows;
    auto pub = xml.find("<pubDate>");
    auto end = xml.find("</pubDate>",pub);
    if (pub == xml.npos || end == xml.npos) return rows;
    std::string date = xml.substr(pub+9,end-pub-9);
    if (date.size() < 16) return rows;
    size_t pos = end;
    while (rows.size() < 8) {
        pos = xml.find("<item>",pos);
        if (pos == xml.npos) break;
        auto link = xml.find("<link>https://github.com/",pos);
        auto close = xml.find("</link>",link);
        if (link == xml.npos || close >= xml.find("</item>",pos)) break;
        const size_t start = link + sizeof("<link>https://github.com/")-1;
        auto name = xml.substr(start,close-start);
        if (name.find('/') == name.npos || name.size() > 150) break;
        rows.push_back({name,{}});
        pos = close;
    }
    if (!rows.empty()) issue = date.substr(5,11);
    return rows;
}
