#include "settings.h"

#include <zgfx/lv_win.h>
#include <zgfx/zz_widgets.h>

#include <img/image.h>
#include <img/wallpaper.h>
#include <stdio.h>
#include <string.h>
#include <zuzu/zuzu.h>

#define MAX_WALLPAPERS 32

static lv_obj_t *g_status;
static FsdConn g_fsd;
static bool g_fsd_up;
static lv_obj_t *g_walls[MAX_WALLPAPERS];
static char g_wall_names[MAX_WALLPAPERS][WALLPAPER_NAME_MAX];
static uint32_t g_nwalls;

static void Picked(const char *name, Err rc)
{
    if (rc == ZUZU_OK)  
        lv_label_set_text_fmt(g_status, "Using %s.", name);
    else
        lv_label_set_text_fmt(g_status, "Could not use and save %s: %s", name, StrToError(rc));
}

static void MarkWallpaper(const char *name)
{
    for (uint32_t i = 0; i < g_nwalls; i++)
        lv_obj_set_state(g_walls[i], LV_STATE_CHECKED, strcmp(g_wall_names[i], name) == 0);
}

static void WallpaperPicked(lv_event_t *e)
{
    const char *name = g_wall_names[(uint32_t)(uintptr_t)lv_event_get_user_data(e)];
    Err rc = ShowWallpaper(GetLvWinConn(), &g_fsd, name);
    if (rc != ZUZU_OK) {
        lv_label_set_text_fmt(g_status, "Could not show %s: %s", name, StrToError(rc));
        return;
    }
    MarkWallpaper(name);
    rc = SaveWallpaper(&g_fsd, name);
    if (rc == ZUZU_OK)
        lv_label_set_text_fmt(g_status, "Using %s.", name);
    else
        lv_label_set_text_fmt(g_status, "Using %s, but could not save it: %s", name,
                              StrToError(rc));
}

static void AddWallpaper(lv_obj_t *list, const char *name)
{
    if (g_nwalls == MAX_WALLPAPERS || strlen(name) >= WALLPAPER_NAME_MAX)
        return;
    strcpy(g_wall_names[g_nwalls], name);
    lv_obj_t *btn = lv_button_create(list);
    lv_obj_t *label = lv_label_create(btn);
    const char *slash = strrchr(name, '/');
    lv_label_set_text(label, slash ? slash + 1 : name);
    lv_obj_add_event_cb(btn, WallpaperPicked, LV_EVENT_CLICKED, (void *)(uintptr_t)g_nwalls);
    g_walls[g_nwalls++] = btn;
}

static void BuildWallpapers(lv_obj_t *parent)
{
    lv_obj_t *group = CreateZzGroup(parent, "Wallpaper");
    lv_obj_set_width(group, LV_PCT(100));
    lv_obj_t *list = lv_obj_create(group);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_gap(list, 6, 0);

    const char *name;
    for (uint32_t i = 0; (name = GetWallpaperName(i)) != NULL; i++)
        AddWallpaper(list, name);
    g_fsd_up = ConnectFs(&g_fsd, FSD_SHM_DEFAULT) == ZUZU_OK;
    if (!g_fsd_up)
        return;
    static FsdDirEntry ent;
    uint32_t got = 0;
    for (uint32_t i = 0;
         ReadDirectory(&g_fsd, WALLPAPER_DIR, i, &ent, 1, &got) == ZUZU_OK && got == 1; i++) {
        char path[WALLPAPER_NAME_MAX + 32];
        snprintf(path, sizeof(path), WALLPAPER_DIR "/%s", ent.name);
        if (IsImageName(ent.name))
            AddWallpaper(list, path);
    }
    char now[WALLPAPER_NAME_MAX];
    GetSavedWallpaper(&g_fsd, now, sizeof(now));
    MarkWallpaper(now);
}

void BuildLook(lv_obj_t *parent)
{
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(parent, 10, 0);

    lv_obj_t *group = CreateZzGroup(parent, "Theme");
    lv_obj_set_width(group, LV_PCT(100));
    lv_obj_set_flex_grow(group, 1);
    CreateZzThemePicker(group, Picked);

    BuildWallpapers(parent);

    g_status = lv_label_create(parent);
    AddZzStyle(g_status, ZZ_STYLE_DIM);
    lv_obj_set_size(g_status, LV_PCT(100), 32);
    lv_label_set_long_mode(g_status, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(g_status, "Build your zuzuOS a new look.");
}
