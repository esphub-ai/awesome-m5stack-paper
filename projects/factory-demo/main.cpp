// SPDX-License-Identifier: MIT
#include "eh_agent.h"
#include "sdkconfig.h"

extern "C" void paper_color_factory_main();

extern "C" void app_main()
{
    ESP_ERROR_CHECK(eh_agent_start());
#if CONFIG_EH_NET_OPENETH
    ESP_ERROR_CHECK(eh_manage_wifi());
#endif
    paper_color_factory_main();
}
