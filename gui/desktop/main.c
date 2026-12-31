#include <zgfx/lv_win.h>
#include <zgfx/zz_theme.h>

#include <fs/fsd_client.h>
#include <litter/litter.h>
#include <string.h>
#include <util/spawn.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "desktop"
#include <util/log.h>

#define PANEL_H 34
#define CELL_W 80
#define CELL_H 74
#define GLYPH_BOX 36
#define FIRST_CHILD_BIT 10
#define MAX_CHILDREN 16
#define LITTER_CLEAN 0xb0a8a2
#define LITTER_FULL 0xe2c64c
#define LITTER_CHECK_MS 2000
#define SETUP_DONE_PATH "/settings/setup"

typedef struct {
    const char *name;
    const char *symbol;
    uint32_t color;
    const char *path;
} Program;

typedef struct {
    Handle task;
    Spid pid;
} Child;

static const Program k_programs[] = {
    {"Filebox", LV_SYMBOL_DIRECTORY, 0xf2c94c, "/bin/files"},
    {"NetSurf", LV_SYMBOL_GPS, 0xd5cbc4, "/bin/netsurf"},
    {"zzsh", LV_SYMBOL_KEYBOARD, 0xd8d8d8, "/bin/term"},
    {"Pictures", LV_SYMBOL_IMAGE, 0x7fc8a9, "/bin/viewer"},
    {"Mines", LV_SYMBOL_WARNING, 0xef6a5a, "/bin/mines"},
    {"Diagnostics", LV_SYMBOL_WIFI, 0x9ccc65, "/bin/diag"},
    {"Settings", LV_SYMBOL_SETTINGS, 0xf2a65a, "/bin/settings"},
    {"Welcome", LV_SYMBOL_HOME, 0xf2b324, "/bin/oobe"},
    {"Litterbox", LV_SYMBOL_TRASH, LITTER_CLEAN, "/bin/litterbox"},
};

#define PROGRAMS (sizeof(k_programs) / sizeof(k_programs[0]))

static Child g_children[MAX_CHILDREN];
static FsdConn g_fsd;
static bool g_fsd_up;
static lv_obj_t *g_cells[PROGRAMS];
static lv_obj_t *g_names[PROGRAMS];
static lv_obj_t *g_litter;
static int g_selected = -1;

static void ReapChild(uint32_t slot)
{
    Child *c = &g_children[slot];
    if (c->task >= 0)
        SysCloseHandle(c->task);
    if (c->pid >= 0)
        DestroyHandle((Handle)c->pid);
    *c = (Child){.task = -1, .pid = -1};
}

#define REAPER(n)                                                                                  \
    static void Reap##n(void) { ReapChild(n); }
REAPER(0)
REAPER(1)
REAPER(2)
REAPER(3)
REAPER(4)
REAPER(5)
REAPER(6)
REAPER(7)
REAPER(8)
REAPER(9)
REAPER(10)
REAPER(11)
REAPER(12)
REAPER(13)
REAPER(14)
REAPER(15)

static const LvWinWake k_reapers[MAX_CHILDREN] = {Reap0,  Reap1,  Reap2,  Reap3, Reap4,  Reap5,
                                                  Reap6,  Reap7,  Reap8,  Reap9, Reap10, Reap11,
                                                  Reap12, Reap13, Reap14, Reap15};

static bool FsdUp(void)
{
    if (!g_fsd_up)
        g_fsd_up = ConnectFs(&g_fsd, FSD_SHM_DEFAULT) == ZUZU_OK;
    return g_fsd_up;
}

static void Launch(const char *path)
{
    uint32_t slot = MAX_CHILDREN;
    for (uint32_t i = 0; i < MAX_CHILDREN; i++) {
        if (g_children[i].task < 0) {
            slot = i;
            break;
        }
    }
    if (slot == MAX_CHILDREN || !FsdUp())
        return;
    Handle image = -1;
    size_t size = 0;
    Err rc = ReadImageFile(&g_fsd, path, &image, &size);
    if (rc != ZUZU_OK) {
        LOG_WARN(LOG_TAG, "cannot read %s: %s", path, StrToError(rc));
        return;
    }
    static const char env[] = "HOME=/\0PWD=/";
    SpawnAttr attr = {.prio = SPAWN_PRIO_INHERIT,
                      .max_prio = SPAWN_PRIO_INHERIT,
                      .envbuf = env,
                      .envbuf_len = sizeof(env),
                      .envc = 2};
    Child *c = &g_children[slot];
    rc = SpawnProcessObjAttr(image, size, strrchr(path, '/') + 1, NULL, 0, 0, &attr, &c->pid,
                             &c->task);
    SysCloseHandle(image);
    if (rc != ZUZU_OK) {
        LOG_WARN(LOG_TAG, "cannot start %s: %s", path, StrToError(rc));
        *c = (Child){.task = -1, .pid = -1};
        return;
    }
    Bind(EVENT_TASK, GetLvWinEvent(), c->task, FIRST_CHILD_BIT + slot);
}

static void Paint(void)
{
    const Theme *t = GetZzTheme();
    bool glass = t->shape == THEME_SHAPE_GLASS;
    lv_obj_set_style_bg_opa(lv_screen_active(), LV_OPA_TRANSP, 0);
    for (int i = 0; i < (int)PROGRAMS; i++) {
        bool on = i == g_selected;
        lv_obj_set_state(g_names[i], LV_STATE_CHECKED, on);
        lv_obj_set_style_radius(g_names[i], glass ? 6 : 0, 0);
        lv_obj_set_style_bg_opa(g_names[i], glass ? 90 : LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(g_names[i], GetZzColor(glass ? 0 : t->desktop), 0);
        lv_obj_set_style_text_color(g_names[i], GetZzColor(t->desktop_text), 0);
        lv_obj_set_style_outline_width(g_names[i], on && !glass ? 1 : 0, 0);
        lv_obj_set_style_outline_color(g_names[i], GetZzColor(t->accent), 0);
        lv_obj_set_style_outline_pad(g_names[i], 0, 0);
    }
}

/** @brief Colours the Litterbox by whether there is something in it. */
static void CheckLitter(lv_timer_t *timer)
{
    (void)timer;
    static int full = -1;
    int now = FsdUp() && !IsLitterEmpty(&g_fsd);
    if (now == full)
        return;
    full = now;
    lv_obj_set_style_text_color(g_litter, GetZzColor(now ? LITTER_FULL : LITTER_CLEAN), 0);
}

static void Select(int i)
{
    if (i == g_selected)
        return;
    g_selected = i;
    Paint();
}

static void Pressed(lv_event_t *e) { Select((int)(uintptr_t)lv_event_get_user_data(e)); }

static void Opened(lv_event_t *e)
{
    Launch(k_programs[(uintptr_t)lv_event_get_user_data(e)].path);
}

static void Background(lv_event_t *e)
{
    if (lv_event_get_target_obj(e) == lv_event_get_current_target_obj(e))
        Select(-1);
}

static void Build(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_pad_all(scr, 6, 0);
    lv_obj_set_style_pad_bottom(scr, PANEL_H + 6, 0);
    lv_obj_set_style_pad_column(scr, 0, 0);
    lv_obj_set_scrollable(scr, false);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN_WRAP);
    lv_obj_add_event_cb(scr, Background, LV_EVENT_PRESSED, NULL);

    for (uint32_t i = 0; i < PROGRAMS; i++) {
        const Program *p = &k_programs[i];
        lv_obj_t *cell = lv_obj_create(scr);
        lv_obj_remove_style_all(cell);
        lv_obj_set_size(cell, CELL_W, CELL_H);
        lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(cell, 3, 0);
        lv_obj_set_clickable(cell, true);
        lv_obj_set_scrollable(cell, false);
        lv_obj_add_event_cb(cell, Pressed, LV_EVENT_PRESSED, (void *)(uintptr_t)i);
        lv_obj_add_event_cb(cell, Opened, LV_EVENT_DOUBLE_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *glyph = lv_label_create(cell);
        lv_obj_set_size(glyph, GLYPH_BOX, GLYPH_BOX);
        lv_obj_set_style_text_font(glyph, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_align(glyph, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(glyph, GetZzColor(p->color), 0);
        lv_label_set_text(glyph, p->symbol);
        if (strcmp(p->path, "/bin/litterbox") == 0)
            g_litter = glyph;

        lv_obj_t *name = lv_label_create(cell);
        lv_label_set_text(name, p->name);
        lv_obj_set_style_pad_hor(name, 4, 0);
        AddZzSelectable(name);
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
        g_cells[i] = cell;
        g_names[i] = name;
    }
    Paint();
}

static void FirstBoot(void)
{
    FsdStat st;
    if (FsdUp() && GetFileStat(&g_fsd, SETUP_DONE_PATH, &st) != ZUZU_OK)
        Launch("/bin/oobe");
}

int main(void)
{
    for (uint32_t i = 0; i < MAX_CHILDREN; i++)
        g_children[i] = (Child){.task = -1, .pid = -1};
    WinSpec spec = {.width = (CELL_W * 2) + 12, .height = 0, .layer = WM_LAYER_DESKTOP,
                    .x = 0, .y = 0, .title = "desktop"};
    Err rc = OpenLvWin(&spec);
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "cannot open the desktop: %s", StrToError(rc));
        return 1;
    }
    for (uint32_t i = 0; i < MAX_CHILDREN; i++)
        SetLvWinWakeHandler(FIRST_CHILD_BIT + i, k_reapers[i]);
    SetLvWinThemeHandler(Paint);
    Build();
    CheckLitter(NULL);
    lv_timer_create(CheckLitter, LITTER_CHECK_MS, NULL);
    FirstBoot();
    RunLvWin();
    return 0;
}
