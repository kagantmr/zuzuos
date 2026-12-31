/**
 * @file
 * @brief Larger widgets that several zuzuOS programs share.
 */

#include <ctype.h>
#include <string.h>
#include <zgfx/lv_win.h>
#include <zgfx/zz_widgets.h>
#include <zuzu/zuzu.h>

#define ENTER_MS 180

static void SetOpa(void *obj, int32_t v) { lv_obj_set_style_opa(obj, (lv_opa_t)v, 0); }
static void SetX(void *obj, int32_t v) { lv_obj_set_style_translate_x(obj, v, 0); }
static void SetY(void *obj, int32_t v) { lv_obj_set_style_translate_y(obj, v, 0); }

static void Animate(lv_obj_t *obj, lv_anim_exec_xcb_t set, int32_t from, int32_t to)
{
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, set);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, ENTER_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

void EnterZz(lv_obj_t *obj, int32_t dx, int32_t dy)
{
    Animate(obj, SetOpa, LV_OPA_TRANSP, LV_OPA_COVER);
    if (dx)
        Animate(obj, SetX, dx, 0);
    if (dy)
        Animate(obj, SetY, dy, 0);
}

static void ShowTab(lv_obj_t *tabs, uint32_t index)
{
    lv_obj_t *bar = lv_obj_get_child(tabs, 0);
    lv_obj_t *pages = lv_obj_get_child(tabs, 1);
    for (uint32_t i = 0; i < lv_obj_get_child_count(bar); i++) {
        lv_obj_set_state(lv_obj_get_child(bar, (int32_t)i), LV_STATE_CHECKED, i == index);
        lv_obj_set_hidden(lv_obj_get_child(pages, (int32_t)i), i != index);
    }
}

static void TabClicked(lv_event_t *e)
{
    lv_obj_t *tabs = lv_event_get_user_data(e);
    int32_t index = lv_obj_get_index(lv_event_get_current_target_obj(e));
    int32_t old = 0;
    while (!lv_obj_has_state(lv_obj_get_child(lv_obj_get_child(tabs, 0), old), LV_STATE_CHECKED))
        old++;
    if (index == old)
        return;
    ShowTab(tabs, (uint32_t)index);
    EnterZz(lv_obj_get_child(lv_obj_get_child(tabs, 1), index), index > old ? 28 : -28, 0);
}

static lv_obj_t *Plain(lv_obj_t *parent, lv_flex_flow_t flow)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_size(obj, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(obj, flow);
    lv_obj_set_scrollable(obj, false);
    return obj;
}

lv_obj_t *CreateZzTabs(lv_obj_t *parent)
{
    lv_obj_t *tabs = Plain(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_height(tabs, LV_PCT(100));
    lv_obj_set_style_pad_row(tabs, 10, 0);
    lv_obj_t *bar = Plain(tabs, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(bar, 4, 0);
    lv_obj_t *pages = lv_obj_create(tabs);
    lv_obj_remove_style_all(pages);
    lv_obj_set_width(pages, LV_PCT(100));
    lv_obj_set_flex_grow(pages, 1);
    lv_obj_set_scrollable(pages, false);
    return tabs;
}

lv_obj_t *AddZzTab(lv_obj_t *tabs, const char *name)
{
    lv_obj_t *btn = lv_button_create(lv_obj_get_child(tabs, 0));
    lv_label_set_text(lv_label_create(btn), name);
    lv_obj_add_event_cb(btn, TabClicked, LV_EVENT_CLICKED, tabs);
    lv_obj_t *page = lv_obj_create(lv_obj_get_child(tabs, 1));
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
    ShowTab(tabs, 0);
    return page;
}

/* ---- themes ---- */

#define CARD_W 100
#define PREVIEW_W 84
#define PREVIEW_H 50

static ZzThemePicked g_theme_picked;

static void Gradient(lv_layer_t *layer, lv_area_t a, uint32_t from, uint32_t to, bool across,
                     int32_t radius)
{
    lv_color_t colors[2] = {lv_color_hex(from), lv_color_hex(to)};
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    if (across)
        lv_grad_horizontal_init(&d.bg_grad);
    else
        lv_grad_vertical_init(&d.bg_grad);
    lv_grad_init_stops(&d.bg_grad, colors, NULL, NULL, 2);
    d.bg_grad.dir = across ? LV_GRAD_DIR_HOR : LV_GRAD_DIR_VER;
    d.radius = radius;
    lv_draw_rect(layer, &d, &a);
}

/** @brief Draws a tiny desktop with one window in a theme's colours. */
static void DrawPreview(lv_event_t *e)
{
    const Theme *t = lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c;
    lv_obj_get_coords(lv_event_get_current_target_obj(e), &c);
    bool glass = t->shape == THEME_SHAPE_GLASS;
    int32_t round = glass ? 3 : 0;
    Gradient(layer, c, t->desktop, glass ? t->desktop_end : t->desktop, false, 0);
    lv_area_t win = {c.x1 + 14, c.y1 + 6, c.x2 - 14, c.y2 - 11};
    Gradient(layer, win, t->face, t->face, false, round);
    lv_area_t bar = {win.x1, win.y1, win.x2, win.y1 + 7};
    Gradient(layer, bar, t->title, t->title_end, !glass, round);
    lv_area_t row = {win.x1 + 4, bar.y2 + 4, win.x2 - 4, bar.y2 + 10};
    Gradient(layer, row, glass ? t->select : t->title, glass ? t->select_end : t->title, false,
             round);
    lv_area_t line = {row.x1, row.y2 + 4, row.x2 - 12, row.y2 + 5};
    Gradient(layer, line, t->text, t->text, false, 0);
    lv_area_t panel = {c.x1, c.y2 - 5, c.x2, c.y2};
    Gradient(layer, panel, t->taskbar, glass ? t->taskbar_end : t->taskbar, false, 0);
}

static void MarkThemes(lv_event_t *e)
{
    lv_obj_t *grid = lv_event_get_current_target_obj(e);
    for (uint32_t i = 0; i < lv_obj_get_child_count(grid); i++)
        lv_obj_set_state(lv_obj_get_child(grid, (int32_t)i), LV_STATE_CHECKED,
                         strcmp(GetThemeAt(i)->name, GetZzTheme()->name) == 0);
}

static void PickTheme(lv_event_t *e)
{
    const Theme *t = lv_event_get_user_data(e);
    Err rc = SetWmTheme(GetLvWinConn(), t->name);
    if (rc == ZUZU_OK)
        rc = SaveTheme(t->name);
    if (g_theme_picked)
        g_theme_picked(t->name, rc);
}

/** @brief Writes a theme's name with capitals and spaces: "jade-dust" is "Jade Dust". */
static void ThemeTitle(const Theme *t, char out[THEME_NAME_MAX])
{
    bool start = true;
    size_t i = 0;
    for (; t->name[i]; i++) {
        out[i] = t->name[i] == '-' ? ' ' : (char)(start ? toupper(t->name[i]) : t->name[i]);
        start = t->name[i] == '-';
    }
    out[i] = '\0';
}

lv_obj_t *CreateZzThemePicker(lv_obj_t *parent, ZzThemePicked picked)
{
    g_theme_picked = picked;
    lv_obj_t *grid = Plain(parent, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_gap(grid, 6, 0);
    for (uint32_t i = 0; i < GetThemeCount(); i++) {
        const Theme *t = GetThemeAt(i);
        lv_obj_t *card = lv_button_create(grid);
        lv_obj_set_size(card, CARD_W, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_all(card, 6, 0);
        lv_obj_set_style_pad_row(card, 4, 0);
        lv_obj_add_event_cb(card, PickTheme, LV_EVENT_CLICKED, (void *)(uintptr_t)t);
        lv_obj_t *view = lv_obj_create(card);
        lv_obj_remove_style_all(view);
        lv_obj_set_size(view, PREVIEW_W, PREVIEW_H);
        lv_obj_set_clickable(view, false);
        lv_obj_add_event_cb(view, DrawPreview, LV_EVENT_DRAW_MAIN, (void *)(uintptr_t)t);
        char title[THEME_NAME_MAX];
        ThemeTitle(t, title);
        lv_label_set_text(lv_label_create(card), title);
    }
    lv_obj_add_event_cb(grid, MarkThemes, LV_EVENT_STYLE_CHANGED, NULL);
    lv_obj_send_event(grid, LV_EVENT_STYLE_CHANGED, NULL);
    return grid;
}

/* ---- dialogs ---- */

static lv_obj_t *g_dialog;
static lv_obj_t *g_dialog_field;
static lv_obj_t *g_dialog_error;
static ZzDialogFn g_dialog_fn;

static void CloseDialog(void)
{
    if (!g_dialog)
        return;
    /* The key or button that got here is still down; its release must not reach another widget. */
    lv_indev_wait_release(lv_indev_active());
    lv_obj_delete_async(g_dialog);
    g_dialog = NULL;
    g_dialog_field = NULL;
}

static void DialogCancel(lv_event_t *e)
{
    (void)e;
    CloseDialog();
}

static void DialogOk(lv_event_t *e)
{
    (void)e;
    if (!g_dialog)
        return;
    const char *why = g_dialog_fn(g_dialog_field ? lv_textarea_get_text(g_dialog_field) : NULL);
    if (why)
        lv_label_set_text(g_dialog_error, why);
    else
        CloseDialog();
}

static void DialogKey(lv_event_t *e)
{
    if (lv_event_get_key(e) != LV_KEY_ESC)
        return;
    lv_event_stop_processing(e);
    CloseDialog();
}

static lv_obj_t *DialogButton(lv_obj_t *parent, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_width(btn, 88);
    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn, DialogKey, LV_EVENT_KEY, NULL);
    return btn;
}

void AskZz(const char *title, const char *text, const char *action, ZzDialogFn fn)
{
    if (g_dialog)
        return;
    g_dialog_fn = fn;
    g_dialog = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(g_dialog);
    lv_obj_set_size(g_dialog, LV_PCT(100), LV_PCT(100));
    lv_obj_set_clickable(g_dialog, true);
    lv_obj_t *box = lv_obj_create(g_dialog);
    lv_obj_set_size(box, 380, LV_SIZE_CONTENT);
    lv_obj_center(box);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    AddZzStyle(box, ZZ_STYLE_POPUP);
    lv_obj_set_style_pad_all(box, 14, 0);
    lv_obj_set_style_pad_row(box, 10, 0);

    lv_obj_t *label = lv_label_create(box);
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_text(label, title);
    if (text) {
        g_dialog_field = lv_textarea_create(box);
        lv_textarea_set_one_line(g_dialog_field, true);
        lv_textarea_set_max_length(g_dialog_field, 255);
        lv_textarea_set_text(g_dialog_field, text);
        lv_obj_set_width(g_dialog_field, LV_PCT(100));
        lv_obj_add_event_cb(g_dialog_field, DialogOk, LV_EVENT_READY, NULL);
        lv_obj_add_event_cb(g_dialog_field, DialogKey,
                            (lv_event_code_t)(LV_EVENT_KEY | LV_EVENT_PREPROCESS), NULL);
    }
    g_dialog_error = lv_label_create(box);
    lv_obj_set_width(g_dialog_error, LV_PCT(100));
    lv_label_set_text(g_dialog_error, "");
    AddZzStyle(g_dialog_error, ZZ_STYLE_BAD);

    lv_obj_t *buttons = Plain(box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(buttons, 6, 0);
    DialogButton(buttons, action, DialogOk);
    lv_obj_t *cancel = DialogButton(buttons, "Cancel", DialogCancel);
    lv_group_focus_obj(g_dialog_field ? g_dialog_field : cancel);
    EnterZz(box, 0, 14);
}
