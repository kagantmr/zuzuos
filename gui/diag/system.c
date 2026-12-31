#include "diag.h"

#include <gfx/client.h>
#include <msg/client.h>
#include <proto/fs.h>
#include <proto/log.h>
#include <proto/net.h>
#include <proto/rnd.h>
#include <proto/time.h>
#include <proto/wm.h>
#include <util/version.h>
#include <zuzu/syspage.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

#define SERVICES_MS 5000

static const struct {
    const char *what;
    const char *service;
} k_services[] = {
    {"Files", FSD_SERVICE}, {"Network", NET_SERVICE},  {"Log", LOG_SERVICE},
    {"Time", TIME_SERVICE}, {"Random", RND_SERVICE},   {"Display", GFX_SERVICE},
    {"Windows", WM_SERVICE},
};
#define SERVICES (sizeof(k_services) / sizeof(k_services[0]))

static lv_obj_t *g_uptime;
static lv_obj_t *g_states[SERVICES];

static void ShowUptime(lv_timer_t *timer)
{
    (void)timer;
    uint32_t s = (uint32_t)(GetUptimeMs() / 1000U);
    lv_label_set_text_fmt(g_uptime, "%u:%02u:%02u", (unsigned)(s / 3600U),
                          (unsigned)(s / 60U % 60U), (unsigned)(s % 60U));
}

static void CheckServices(lv_timer_t *timer)
{
    (void)timer;
    for (size_t i = 0; i < SERVICES; i++) {
        Handle port;
        bool found = FindService(k_services[i].service, TIMEOUT_POLL, &port) == ZUZU_OK;
        if (found)
            CloseHandle(&port);
        lv_label_set_text(g_states[i], found ? "registered" : "not found");
        lv_obj_set_style_text_color(
            g_states[i], GetZzColor(found ? GetZzTheme()->good : GetZzTheme()->bad), 0);
    }
}

static lv_obj_t *Column(lv_obj_t *parent)
{
    lv_obj_t *col = lv_obj_create(parent);
    lv_obj_remove_style_all(col);
    lv_obj_set_height(col, LV_PCT(100));
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 12, 0);
    return col;
}

void BuildSystem(lv_obj_t *page)
{
    const Syspage *sp = (const Syspage *)SYSPAGE;
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(page, 12, 0);
    lv_obj_t *left = Column(page);
    lv_obj_t *right = Column(page);

    lv_obj_t *soft = CreateZzGroup(left, "Software");
    lv_obj_set_width(soft, LV_PCT(100));
    lv_label_set_text(CreateZzKeyValue(soft, "zuzuOS"), ZUZUOS_VERSION);
    lv_label_set_text(CreateZzKeyValue(soft, "Kernel"), sp->version);
    lv_label_set_text(CreateZzKeyValue(soft, "Kernel built"), sp->build);
    g_uptime = CreateZzKeyValue(soft, "Running for");

    lv_obj_t *hard = CreateZzGroup(left, "Hardware");
    lv_obj_set_width(hard, LV_PCT(100));
    lv_label_set_text(CreateZzKeyValue(hard, "Machine"), sp->machine);
    lv_label_set_text(CreateZzKeyValue(hard, "Processor"), sp->cpu);
    lv_label_set_text_fmt(CreateZzKeyValue(hard, "Memory"), "%u MB",
                          (unsigned)(sp->mem_total_kb / 1024U));
    lv_label_set_text_fmt(CreateZzKeyValue(hard, "Timer"), "%u.%02u MHz",
                          (unsigned)(sp->counter_freq / 1000000U),
                          (unsigned)(sp->counter_freq / 10000U % 100U));
    GfxInfo gfx;
    if (GetDisplayInfo(&gfx) == ZUZU_OK)
        lv_label_set_text_fmt(CreateZzKeyValue(hard, "Display"), "%u x %u",
                              (unsigned)gfx.mode.width, (unsigned)gfx.mode.height);

    lv_obj_t *services = CreateZzGroup(right, "Services");
    lv_obj_set_width(services, LV_PCT(100));
    for (size_t i = 0; i < SERVICES; i++)
        g_states[i] = CreateZzKeyValue(services, k_services[i].what);

    lv_obj_t *devices = CreateZzGroup(right, "Devices");
    lv_obj_set_width(devices, LV_PCT(100));
    lv_obj_set_flex_grow(devices, 1);
    lv_obj_set_scrollable(devices, true);
    for (uint32_t i = 0; i < sp->dev_count && i < SYSPAGE_MAX_DEVICES; i++) {
        lv_obj_t *label = lv_label_create(devices);
        lv_label_set_text_fmt(label, "%.*s", (int)sizeof(sp->devs[i].name), sp->devs[i].name);
    }

    ShowUptime(NULL);
    CheckServices(NULL);
    lv_timer_create(ShowUptime, 1000, NULL);
    lv_timer_create(CheckServices, SERVICES_MS, NULL);
}
