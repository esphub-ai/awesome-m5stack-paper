#pragma once

#include <M5GFX.h>
#include "ranking.hpp"

inline void draw_ranking(M5Canvas &canvas, const std::vector<Repository> &rows, const std::string &issue) {
    canvas.fillSprite(TFT_WHITE);
    canvas.setTextColor(TFT_BLACK);
    canvas.setFont(&lgfx::fonts::Font4);
    canvas.drawString("GitHub Trending", 12, 10);
    canvas.setFont(&lgfx::fonts::Font2);
    canvas.drawString(("Daily  /  All languages    " + issue).c_str(), 14, 42);
    for (size_t i = 0; i < rows.size(); ++i) {
        int y = 70 + 65*i;
        canvas.drawFastHLine(12,y,376,TFT_BLACK);
        auto slash = rows[i].name.find('/');
        std::string repo = rows[i].name.substr(slash+1);
        canvas.setFont(&lgfx::fonts::Font2);
        std::string caption = std::to_string(i+1) + ". " + rows[i].name.substr(0,slash);
        if (!rows[i].stars.empty()) caption += "   +" + rows[i].stars + " today";
        canvas.drawString(caption.c_str(),14,y+4);
        canvas.setFont(&lgfx::fonts::Font4);
        if (canvas.textWidth(repo.c_str())>370) canvas.setFont(&lgfx::fonts::Font2);
        canvas.drawString(repo.c_str(),14,y+25);
    }
}
