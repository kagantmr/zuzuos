/**
 * @file
 * @brief Litterbox: look through deleted files, put them back or empty it.
 */

#include <litter/litter.h>
#include <string.h>
#include <zgfx/lv_win.h>
#include <zgfx/zz_widgets.h>
#include <zuzu/zuzu.h>

#define MAX_ITEMS 128
#define CHECK_MS 1000

static FsdConn g_fsd;
static bool g_up;
static LitterItem g_items[MAX_ITEMS];
static uint32_t g_count;
static int g_picked = -1;
static lv_obj_t *g_list;
static lv_obj_t *g_rows[MAX_ITEMS];
static lv_obj_t *g_status;
static lv_obj_t *g_restore;
static lv_obj_t *g_empty;

static void Pick(int i)
{
    g_picked = i;
    for (uint32_t r = 0; r < g_count; r++)
        lv_obj_set_state(g_rows[r], LV_STATE_CHECKED, (int)r == i);
    lv_obj_set_state(g_restore, LV_STATE_DISABLED, i < 0);
    lv_obj_set_state(g_empty, LV_STATE_DISABLED, g_count == 0);
    if (i >= 0)
        lv_label_set_text_fmt(g_status, "Deleted from %s", g_items[i].from);
    else if (!g_up)
        lv_label_set_text(g_status, "The file system is not available.");
    else if (g_count == 0)
        lv_label_set_text(g_status, "The Litterbox is clean.");
    else
        lv_label_set_text_fmt(g_status, "%u item%s", (unsigned)g_count, g_count == 1 ? "" : "s");
}

static void Clicked(lv_event_t *e) { Pick((int)(uintptr_t)lv_event_get_user_data(e)); }

static void Show(void)
{
    lv_obj_clean(g_list);
    g_count = 0;
    if (g_up)
        (void)ListLitter(&g_fsd, g_items, MAX_ITEMS, &g_count);
    for (uint32_t i = 0; i < g_count; i++) {
        const LitterItem *item = &g_items[i];
        lv_obj_t *row = lv_obj_create(g_list);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_ver(row, 4, 0);
        lv_obj_set_style_pad_hor(row, 6, 0);
        lv_obj_set_style_pad_column(row, 8, 0);
        lv_obj_set_clickable(row, true);
        AddZzSelectable(row);
        lv_obj_add_event_cb(row, Clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        bool dir = item->type == FSD_TYPE_DIR;
        lv_label_set_text(lv_label_create(row), dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE);
        lv_obj_t *name = lv_label_create(row);
        lv_label_set_text(name, strrchr(item->from, '/') + 1);
        lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_flex_grow(name, 1);
        if (!dir)
            lv_label_set_text_fmt(lv_label_create(row), "%u KB",
                                  (unsigned)((item->size + 1023U) / 1024U));
        g_rows[i] = row;
    }
    Pick(-1);
}

static void Restore(lv_event_t *e)
{
    (void)e;
    if (g_picked < 0)
        return;
    LitterItem item = g_items[g_picked];
    Err rc = RestoreLitter(&g_fsd, &item);
    Show();
    if (rc == ZUZU_OK)
        lv_label_set_text_fmt(g_status, "Put back %s", item.from);
    else if (rc == ERR_DUPLICATE)
        lv_label_set_text_fmt(g_status, "There is something else at %s now.", item.from);
    else
        lv_label_set_text_fmt(g_status, "Could not put it back: %s", StrToError(rc));
}

static const char *DoEmpty(const char *unused)
{
    (void)unused;
    Err rc = EmptyLitter(&g_fsd);
    Show();
    return rc == ZUZU_OK ? NULL : StrToError(rc);
}

static void Empty(lv_event_t *e)
{
    (void)e;
    AskZz("Delete everything in the Litterbox? This cannot be undone.", NULL, "Empty", DoEmpty);
}

/** @brief Shows what other programs put in or took out. */
static void Check(lv_timer_t *timer)
{
    (void)timer;
    static LitterItem now[MAX_ITEMS];
    uint32_t count = 0;
    if (!g_up || ListLitter(&g_fsd, now, MAX_ITEMS, &count) != ZUZU_OK)
        return;
    bool same = count == g_count;
    for (uint32_t i = 0; same && i < count; i++)
        same = now[i].number == g_items[i].number && strcmp(now[i].from, g_items[i].from) == 0;
    if (!same)
        Show();
}

static lv_obj_t *Button(lv_obj_t *parent, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_label_set_text(lv_label_create(btn), text);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    return btn;
}

static void Build(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(root, 8, 0);
    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(bar, 8, 0);
    g_restore = Button(bar, "Restore", Restore);
    g_empty = Button(bar, "Empty", Empty);

    g_list = lv_obj_create(root);
    lv_obj_set_width(g_list, LV_PCT(100));
    lv_obj_set_flex_grow(g_list, 1);
    lv_obj_set_flex_flow(g_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(g_list, 0, 0);
    AddZzSunken(g_list);

    g_status = lv_label_create(root);
    AddZzStyle(g_status, ZZ_STYLE_DIM);
    lv_obj_set_width(g_status, LV_PCT(100));
    lv_label_set_long_mode(g_status, LV_LABEL_LONG_MODE_DOTS);

    g_up = ConnectFs(&g_fsd, FSD_SHM_DEFAULT) == ZUZU_OK;
    Show();
    lv_timer_create(Check, CHECK_MS, NULL);
}

int main(void)
{
    WinSpec spec = {.width = 460, .height = 340, .layer = WM_LAYER_NORMAL, .title = "Litterbox"};
    if (OpenLvWin(&spec) != ZUZU_OK)
        return 1;
    Build(CreateZzRoot());
    RunLvWin();
    return 0;
}
