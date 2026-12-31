/**
 * @file
 * @brief Diagnostics: the machine, its memory, disk, network and log in one window.
 */

#include "diag.h"

#include <zgfx/lv_win.h>
#include <zgfx/zz_widgets.h>

static const struct {
    const char *name;
    void (*build)(lv_obj_t *page);
} k_pages[] = {
    {"System", BuildSystem}, {"Memory", BuildMemory},   {"Disk", BuildDisk},
    {"Network", BuildNetwork}, {"Logs", BuildLogs},
};
#define PAGES (sizeof(k_pages) / sizeof(k_pages[0]))

static void Rethemed(void)
{
    RethemeMemory();
    RethemeNetwork();
}

int main(void)
{
    WinSpec spec = {.width = 820, .height = 600, .layer = WM_LAYER_NORMAL, .title = "Diagnostics"};
    if (OpenLvWin(&spec) != ZUZU_OK)
        return 1;
    lv_obj_t *tabs = CreateZzTabs(CreateZzRoot());
    for (size_t i = 0; i < PAGES; i++)
        k_pages[i].build(AddZzTab(tabs, k_pages[i].name));
    SetLvWinThemeHandler(Rethemed);
    RunLvWin();
    return 0;
}
