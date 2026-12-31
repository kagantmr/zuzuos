/**
 * @file
 * @brief Settings.
 */

#include "settings.h"

#include <zgfx/lv_win.h>
#include <zgfx/zz_widgets.h>

int main(void)
{
    WinSpec spec = {.width = 480, .height = 500, .layer = WM_LAYER_NORMAL, .title = "Settings"};
    if (OpenLvWin(&spec) != ZUZU_OK)
        return 1;
    lv_obj_t *tabs = CreateZzTabs(CreateZzRoot());
    BuildLook(AddZzTab(tabs, "Look"));
    BuildClock(AddZzTab(tabs, "Clock"));
    BuildNetwork(AddZzTab(tabs, "Network"));
    RunLvWin();
    return 0;
}
