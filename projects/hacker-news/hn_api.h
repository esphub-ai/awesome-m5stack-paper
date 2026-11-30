#pragma once

#include "hn_types.h"
#include <string>
#include <vector>

// Fetch up to 24 Hacker News stories for the selected feed via Algolia HN API.
// Returns true on success; on failure, fills err_out with a concise message.
bool hn_fetch_feed(HnFeed feed, std::vector<HnStory>& stories_out, int64_t& server_epoch_out, std::string& err_out);

// Fetch up to 16 comments for a given story object_id via Algolia HN API.
// Returns true on success; on failure, fills err_out with a concise message.
bool hn_fetch_comments(const std::string& object_id, std::vector<HnComment>& comments_out, int64_t& server_epoch_out, std::string& err_out);

// Format relative age string (e.g., "12m", "3h", "2d") given unix timestamps.
std::string hn_format_age(int64_t created_at_i, int64_t now_epoch);
