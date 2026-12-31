/**
 * @file
 * @brief Minesweeper.
 */

#include "field.h"

#include <zgfx/lv_win.h>
#include <zgfx/zz_theme.h>

#include <proto/input.h>
#include <rnd/rnd.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

#define CELL_MAX 40
#define TICK_MS 200

typedef struct {
    const char *name;
    int cols;
    int rows;
    int mines;
} Level;

static const Level k_levels[] = {
    {"Beginner", 9, 9, 10}, {"Intermediate", 16, 16, 40}, {"Expert", 30, 16, 99}};
#define LEVELS (sizeof(k_levels) / sizeof(k_levels[0]))

static const uint32_t k_light[9] = {0,        0x0000d0, 0x007800, 0xd00000, 0x000078,
                                    0x780000, 0x007878, 0x101010, 0x606060};
static const uint32_t k_dark[9] = {0,        0x7fb0ff, 0x7fd88a, 0xff8a80, 0xb79cff,
                                   0xffb070, 0x70d8d8, 0xf0f0f0, 0xb0b0b0};

static Field g_field;
static uint32_t g_level;
static lv_obj_t *g_board;
static lv_obj_t *g_left;
static lv_obj_t *g_time;
static lv_obj_t *g_status;
static lv_obj_t *g_level_buttons[LEVELS];
static uint64_t g_started;
static int32_t g_cell;

static uint32_t Seed(void)
{
    static Handle rnd = HANDLE_NONE;
    uint32_t seed = 0;
    if (rnd < 0 && FindService(RND_SERVICE, 0, &rnd) != ZUZU_OK)
        rnd = HANDLE_NONE;
    if (rnd < 0 || GetRandom(rnd, &seed, sizeof(seed)) != ZUZU_OK)
        seed = (uint32_t)GetUptimeCounts();
    return seed;
}

static void Fill(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb,
                 int32_t radius)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = GetZzColor(rgb);
    d.radius = radius;
    lv_area_t a = {x, y, x + w - 1, y + h - 1};
    lv_draw_rect(layer, &d, &a);
}

static void DrawFlag(lv_layer_t *layer, int32_t x, int32_t y, int32_t s, bool wrong)
{
    const Theme *t = GetZzTheme();
    int32_t pole = x + (s / 2) + (s / 12);
    int32_t half = s / 6;
    for (int32_t i = 0; i <= half * 2; i++) {
        int32_t w = (i <= half ? i : (half * 2) - i) * 2;
        Fill(layer, pole - w, y + (s / 5) + i, w, 1, 0xd02020, 0);
    }
    Fill(layer, pole, y + (s / 5), 2, s / 2, t->text, 0);
    Fill(layer, x + (s / 4), y + (s * 7 / 10), s / 2, s / 10, t->text, 0);
    if (!wrong)
        return;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = GetZzColor(t->text);
    d.width = 2;
    d.p1 = (lv_point_precise_t){x + 4, y + 4};
    d.p2 = (lv_point_precise_t){x + s - 5, y + s - 5};
    lv_draw_line(layer, &d);
    d.p1.x = x + s - 5;
    d.p2.x = x + 4;
    lv_draw_line(layer, &d);
}

static void DrawMine(lv_layer_t *layer, int32_t x, int32_t y, int32_t s)
{
    uint32_t ink = GetZzTheme()->text;
    int32_t r = s / 4;
    int32_t cx = x + (s / 2);
    int32_t cy = y + (s / 2);
    Fill(layer, cx - r - 3, cy - 1, (r * 2) + 6, 2, ink, 0);
    Fill(layer, cx - 1, cy - r - 3, 2, (r * 2) + 6, ink, 0);
    Fill(layer, cx - r, cy - r, r * 2, r * 2, ink, LV_RADIUS_CIRCLE);
    Fill(layer, cx - (r / 2), cy - (r / 2), 3, 3, GetZzTheme()->field, 0);
}

static void DrawNumber(lv_layer_t *layer, int32_t x, int32_t y, int32_t s, int n)
{
    char text[2] = {(char)('0' + n), '\0'};
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = s >= 32 ? &lv_font_montserrat_28 : &lv_font_montserrat_20;
    d.color = GetZzColor(GetZzTheme()->dark ? k_dark[n] : k_light[n]);
    d.align = LV_TEXT_ALIGN_CENTER;
    d.text = text;
    d.text_local = 1;
    int32_t top = y + ((s - lv_font_get_line_height(d.font)) / 2);
    lv_area_t a = {x, top, x + s - 1, top + lv_font_get_line_height(d.font) - 1};
    lv_draw_label(layer, &d, &a);
}

static void DrawCell(lv_layer_t *layer, int32_t x, int32_t y, int i)
{
    const Theme *t = GetZzTheme();
    const Cell *c = &g_field.cells[i];
    int32_t s = g_cell;
    bool over = g_field.state == FIELD_LOST;
    if (c->open || (over && c->mine && !c->flag)) {
        Fill(layer, x, y, s, s, t->shadow, 0);
        Fill(layer, x + 1, y + 1, s - 1, s - 1, i == g_field.hit ? 0xe04040 : t->field, 0);
        if (!c->open)
            DrawMine(layer, x, y, s);
        else if (c->near)
            DrawNumber(layer, x, y, s, c->near);
        return;
    }
    if (t->shape == THEME_SHAPE_GLASS) {
        Fill(layer, x, y, s - 1, s - 1, t->title_end, 4);
        Fill(layer, x + 1, y + 1, s - 3, (s - 3) / 2, t->title, 4);
    } else {
        Fill(layer, x, y, s, s, t->shadow, 0);
        Fill(layer, x, y, s - 2, s - 2, t->light, 0);
        Fill(layer, x + 2, y + 2, s - 4, s - 4, t->face, 0);
    }
    if (c->flag || (g_field.state == FIELD_WON && c->mine))
        DrawFlag(layer, x, y, s, over && !c->mine);
}

static void DrawBoard(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(g_board, &a);
    for (int row = 0; row < g_field.rows; row++) {
        for (int col = 0; col < g_field.cols; col++) {
            int32_t x = a.x1 + (col * g_cell);
            int32_t y = a.y1 + (row * g_cell);
            const lv_area_t *clip = &layer->_clip_area;
            if (x > clip->x2 || y > clip->y2 || x + g_cell <= clip->x1 || y + g_cell <= clip->y1)
                continue;
            DrawCell(layer, x, y, (row * g_field.cols) + col);
        }
    }
}

static void ShowTime(void)
{
    uint32_t s = g_started ? (uint32_t)((GetUptimeMs() - g_started) / 1000u) : 0;
    lv_label_set_text_fmt(g_time, "Time: %u", (unsigned)(s > 999 ? 999 : s));
}

static void Update(void)
{
    if (g_field.state == FIELD_PLAYING && !g_started)
        g_started = GetUptimeMs();
    lv_label_set_text_fmt(g_left, "Mines: %d",
                          g_field.state == FIELD_WON ? 0 : g_field.mines - g_field.flags);
    ShowTime();
    lv_label_set_text(g_status, g_field.state == FIELD_WON    ? "You cleared the field!"
                                : g_field.state == FIELD_LOST ? "Boom. Press New game to try again."
                                                              : "Left click: Open, Right click: Flag");
    lv_obj_invalidate(g_board);
}

static void OnTick(lv_timer_t *timer)
{
    (void)timer;
    if (g_field.state == FIELD_PLAYING)
        ShowTime();
}

static void NewGame(void)
{
    const Level *l = &k_levels[g_level];
    StartField(&g_field, l->cols, l->rows, l->mines, Seed());
    g_started = 0;
    lv_obj_t *area = lv_obj_get_parent(g_board);
    int32_t w = lv_obj_get_content_width(area) / l->cols;
    int32_t h = lv_obj_get_content_height(area) / l->rows;
    g_cell = w < h ? w : h;
    if (g_cell > CELL_MAX)
        g_cell = CELL_MAX;
    lv_obj_set_size(g_board, g_cell * l->cols, g_cell * l->rows);
    for (uint32_t i = 0; i < LEVELS; i++)
        lv_obj_set_state(g_level_buttons[i], LV_STATE_CHECKED, i == g_level);
    Update();
}

static void Again(lv_event_t *e)
{
    (void)e;
    NewGame();
}

static void PickLevel(lv_event_t *e)
{
    g_level = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    NewGame();
}

static bool CellAt(int32_t x, int32_t y, int *col, int *row)
{
    lv_area_t a;
    lv_obj_get_coords(g_board, &a);
    if (x < a.x1 || y < a.y1 || x > a.x2 || y > a.y2)
        return false;
    *col = (int)((x - a.x1) / g_cell);
    *row = (int)((y - a.y1) / g_cell);
    return *col < g_field.cols && *row < g_field.rows;
}

static void Clicked(lv_event_t *e)
{
    (void)e;
    lv_point_t p;
    int col;
    int row;
    lv_indev_get_point(lv_indev_active(), &p);
    if (!CellAt(p.x, p.y, &col, &row))
        return;
    if (g_field.cells[(row * g_field.cols) + col].open)
        OpenAround(&g_field, col, row);
    else
        OpenCell(&g_field, col, row);
    Update();
}

static void OtherButton(uint16_t code, bool down, int32_t x, int32_t y)
{
    int col;
    int row;
    if (code != INPUT_BTN_RIGHT || !down || !CellAt(x, y, &col, &row))
        return;
    ToggleFlag(&g_field, col, row);
    Update();
}

static lv_obj_t *Row(lv_obj_t *parent)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 8, 0);
    return row;
}

static lv_obj_t *Button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, uint32_t arg)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, (void *)(uintptr_t)arg);
    return btn;
}

static void Build(lv_obj_t *parent)
{
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(parent, 8, 0);

    lv_obj_t *bar = Row(parent);
    Button(bar, "New game", Again, 0);
    for (uint32_t i = 0; i < LEVELS; i++)
        g_level_buttons[i] = Button(bar, k_levels[i].name, PickLevel, i);
    lv_obj_t *space = lv_obj_create(bar);
    lv_obj_remove_style_all(space);
    lv_obj_set_height(space, 1);
    lv_obj_set_flex_grow(space, 1);
    g_left = lv_label_create(bar);
    lv_obj_set_width(g_left, 90);
    g_time = lv_label_create(bar);
    lv_obj_set_width(g_time, 80);

    lv_obj_t *area = lv_obj_create(parent);
    lv_obj_remove_style_all(area);
    lv_obj_set_width(area, LV_PCT(100));
    lv_obj_set_flex_grow(area, 1);
    lv_obj_set_scrollable(area, false);
    g_board = lv_obj_create(area);
    lv_obj_remove_style_all(g_board);
    lv_obj_set_clickable(g_board, true);
    lv_obj_set_scrollable(g_board, false);
    lv_obj_center(g_board);
    lv_obj_add_event_cb(g_board, DrawBoard, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(g_board, Clicked, LV_EVENT_CLICKED, NULL);

    g_status = lv_label_create(parent);
    lv_label_set_text(g_status, "");
    lv_obj_update_layout(parent);
}

int main(void)
{
    WinSpec spec = {.width = 752, .height = 490, .layer = WM_LAYER_NORMAL, .title = "Mines"};
    if (OpenLvWin(&spec) != ZUZU_OK)
        return 1;
    Build(CreateZzRoot());
    NewGame();
    SetLvWinButtonHandler(OtherButton);
    lv_timer_create(OnTick, TICK_MS, NULL);
    RunLvWin();
    return 0;
}
