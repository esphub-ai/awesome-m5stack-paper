#pragma once

#include "trends_types.h"
#include <string>
#include <vector>

// Fetch live X (Twitter) trends for the given region from getdaytrends.com.
// Populates up to 36 readable trends with tweet volume, 8-hour rank sparklines, and X search URLs.
bool trends_fetch(TrendRegion region,
                  std::vector<XTrend>& trends_out,
                  std::string& updated_utc_out,
                  std::string& err_out);
