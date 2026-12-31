/**
 * @file
 * @brief The picture viewer, it can show PNG, JPEG and BMP files.
 */

#include <zgfx/lv_win.h>
#include <zgfx/zz_theme.h>

#include <img/image.h>
#include <img/wallpaper.h>
#include <stdio.h>
#include <string.h>
#include <zuzu/zuzu.h>

#define MAX_PICTURES 128
#define BATCH 16
#define PATH_MAX_LEN WALLPAPER_NAME_MAX
#define ZOOM_MAX_STEP (IMAGE_ONE * 64)
#define ZOOM_MIN_STEP (IMAGE_ONE / 16)

static FsdConn g_fsd;
static char g_dir[PATH_MAX_LEN];
static char g_names[MAX_PICTURES][FSD_NAME_MAX];
static uint32_t g_count;
static uint32_t g_current;
static char g_path[PATH_MAX_LEN];

static Image g_img;
static ImageView g_view;
static bool g_fitted;
static Shm g_px;
static int32_t g_w;
static int32_t g_h;
static lv_obj_t *g_canvas;
static lv_obj_t *g_status;
static lv_obj_t *g_message;
static lv_obj_t *g_steps[2];
static lv_obj_t *g_tools[4];

static void ShowStatus(void)
{
    if (!g_img.rgb)
        return;
    int64_t percent = ((100 * (int64_t)IMAGE_ONE) + (g_view.step / 2)) / g_view.step;
    lv_label_set_text_fmt(g_status, "%s   %u x %u   %d%%   %u of %u", g_names[g_current],
                          (unsigned)g_img.width, (unsigned)g_img.height, (int)percent,
                          (unsigned)g_current + 1u, (unsigned)g_count);
}

static int64_t Clamp(int64_t pos, uint32_t image, int32_t view)
{
    int64_t room = ((int64_t)image * IMAGE_ONE) - (g_view.step * view);
    if (room <= 0)
        return room / 2;
    return pos < 0 ? 0 : pos > room ? room : pos;
}

static void Redraw(void)
{
    if (!g_px.ptr)
        return;
    g_view.background = lv_color_to_u16(GetZzColor(GetZzTheme()->shadow));
    if (g_img.rgb) {
        g_view.x = Clamp(g_view.x, g_img.width, g_w);
        g_view.y = Clamp(g_view.y, g_img.height, g_h);
    }
    DrawImage(&g_img, &g_view, g_px.ptr, (uint32_t)g_w, (uint32_t)g_h);
    lv_obj_invalidate(g_canvas);
    ShowStatus();
}

static void Fit(void)
{
    int64_t sx = (((int64_t)g_img.width * IMAGE_ONE) + g_w - 1) / g_w;
    int64_t sy = (((int64_t)g_img.height * IMAGE_ONE) + g_h - 1) / g_h;
    g_view.step = sx > sy ? sx : sy;
    if (g_view.step < IMAGE_ONE)
        g_view.step = IMAGE_ONE;
    g_fitted = true;
    Redraw();
}

static void SetStep(int64_t step)
{
    step = step > ZOOM_MAX_STEP ? ZOOM_MAX_STEP : step < ZOOM_MIN_STEP ? ZOOM_MIN_STEP : step;
    g_view.x += (g_view.step - step) * g_w / 2;
    g_view.y += (g_view.step - step) * g_h / 2;
    g_view.step = step;
    g_fitted = false;
    Redraw();
}

static void Open(uint32_t index)
{
    FreeImage(&g_img);
    g_current = index;
    Err rc = ERR_BADARG;
    int n = snprintf(g_path, sizeof(g_path), "%s/%s", strcmp(g_dir, "/") == 0 ? "" : g_dir,
                     g_names[index]);
    if (n > 0 && (size_t)n < sizeof(g_path))
        rc = LoadImage(&g_fsd, g_path, &g_img);
    char title[FSD_NAME_MAX + 16];
    snprintf(title, sizeof(title), "%s - Pictures", g_names[index]);
    (void)SetWindowTitle(GetLvWinWindow(), title);
    for (size_t i = 0; i < sizeof(g_tools) / sizeof(g_tools[0]); i++)
        lv_obj_set_state(g_tools[i], LV_STATE_DISABLED, rc != ZUZU_OK);
    for (size_t i = 0; i < 2; i++)
        lv_obj_set_state(g_steps[i], LV_STATE_DISABLED, g_count < 2);
    lv_obj_set_hidden(g_message, rc == ZUZU_OK);
    if (rc == ZUZU_OK) {
        Fit();
        return;
    }
    lv_label_set_text(g_message, rc == ERR_MALFORMED  ? "This picture is damaged or of a kind that "
                                                        "cannot be shown."
                                 : rc == ERR_OVERFLOW ? "This picture is too large."
                                 : rc == ERR_NOMEM    ? "There is not enough memory."
                                                      : StrToError(rc));
    lv_label_set_text(g_status, g_names[index]);
    Redraw();
}

static void Previous(lv_event_t *e)
{
    (void)e;
    if (g_count > 1)
        Open((g_current + g_count - 1u) % g_count);
}

static void Next(lv_event_t *e)
{
    (void)e;
    if (g_count > 1)
        Open((g_current + 1u) % g_count);
}

static void ZoomIn(lv_event_t *e)
{
    (void)e;
    SetStep(g_view.step * 2 / 3);
}

static void ZoomOut(lv_event_t *e)
{
    (void)e;
    SetStep(g_view.step * 3 / 2);
}

static void FitOrFull(lv_event_t *e)
{
    (void)e;
    if (g_fitted)
        SetStep(IMAGE_ONE);
    else
        Fit();
}

static void UseAsWallpaper(lv_event_t *e)
{
    (void)e;
    Err rc = ShowWallpaper(GetLvWinConn(), &g_fsd, g_path);
    if (rc == ZUZU_OK)
        rc = SaveWallpaper(&g_fsd, g_path);
    if (rc == ZUZU_OK)
        lv_label_set_text_fmt(g_status, "Set wallpaper to %s", g_path);
    else
        lv_label_set_text_fmt(g_status, "Could not make %s the wallpaper: %s", g_path, StrToError(rc));
}

static void Dragged(lv_event_t *e)
{
    (void)e;
    lv_point_t v;
    lv_indev_get_vect(lv_indev_active(), &v);
    if (!g_img.rgb || (v.x == 0 && v.y == 0))
        return;
    g_view.x -= v.x * g_view.step;
    g_view.y -= v.y * g_view.step;
    Redraw();
}

static void Key(lv_event_t *e)
{
    switch (lv_event_get_key(e)) {
    case LV_KEY_LEFT:
        Previous(e);
        break;
    case LV_KEY_RIGHT:
        Next(e);
        break;
    case '+':
    case '=':
        if (g_img.rgb)
            ZoomIn(e);
        break;
    case '-':
        if (g_img.rgb)
            ZoomOut(e);
        break;
    default:
        break;
    }
}

/** @brief Lists the pictures in g_dir. @return The index of @p name, or 0. */
static uint32_t ListPictures(const char *name)
{
    static FsdDirEntry batch[BATCH];
    uint32_t found = 0;
    uint32_t start = 0;
    uint32_t got = 0;
    while (g_count < MAX_PICTURES &&
           ReadDirectory(&g_fsd, g_dir, start, batch, BATCH, &got) == ZUZU_OK && got > 0) {
        for (uint32_t i = 0; i < got && g_count < MAX_PICTURES; i++) {
            if (batch[i].type == FSD_TYPE_DIR || !IsImageName(batch[i].name))
                continue;
            if (name && strcmp(batch[i].name, name) == 0)
                found = g_count;
            strcpy(g_names[g_count++], batch[i].name);
        }
        start += got;
    }
    return found;
}

static lv_obj_t *Button(lv_obj_t *parent, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    lv_group_remove_obj(btn);
    return btn;
}

static Err Build(lv_obj_t *parent)
{
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(parent, 8, 0);

    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(bar, 8, 0);
    g_steps[0] = Button(bar, LV_SYMBOL_LEFT, Previous);
    g_steps[1] = Button(bar, LV_SYMBOL_RIGHT, Next);
    g_tools[0] = Button(bar, LV_SYMBOL_MINUS, ZoomOut);
    g_tools[1] = Button(bar, LV_SYMBOL_PLUS, ZoomIn);
    g_tools[2] = Button(bar, "Fit / 100%", FitOrFull);
    g_tools[3] = Button(bar, "Use as wallpaper", UseAsWallpaper);

    lv_obj_t *well = lv_obj_create(parent);
    lv_obj_set_width(well, LV_PCT(100));
    lv_obj_set_flex_grow(well, 1);
    AddZzSunken(well);
    lv_obj_set_style_pad_all(well, 0, 0);
    lv_obj_set_scrollable(well, false);

    g_status = lv_label_create(parent);
    lv_obj_set_width(g_status, LV_PCT(100));
    lv_label_set_long_mode(g_status, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(g_status, "");

    lv_obj_update_layout(parent);
    g_w = lv_obj_get_content_width(well);
    g_h = lv_obj_get_content_height(well);
    TRY(CreateSharedMemory(&g_px, (size_t)g_w * (size_t)g_h * sizeof(uint16_t)));
    g_canvas = lv_canvas_create(well);
    lv_canvas_set_buffer(g_canvas, g_px.ptr, g_w, g_h, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_clickable(g_canvas, true);
    lv_obj_add_event_cb(g_canvas, Dragged, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(g_canvas, Key, LV_EVENT_KEY, NULL);
    lv_group_add_obj(lv_group_get_default(), g_canvas);

    g_message = lv_label_create(well);
    lv_obj_set_width(g_message, LV_PCT(70));
    lv_obj_set_style_text_align(g_message, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(g_message, lv_color_white(), 0);
    lv_obj_center(g_message);
    return ZUZU_OK;
}

int main(int argc, char **argv)
{
    WinSpec spec = {.width = 720, .height = 580, .layer = WM_LAYER_NORMAL, .title = "Pictures"};
    if (OpenLvWin(&spec) != ZUZU_OK)
        return 1;
    if (Build(CreateZzRoot()) != ZUZU_OK)
        return 1;
    SetLvWinThemeHandler(Redraw);

    const char *path = argc > 1 && argv[1][0] == '/' ? argv[1] : WALLPAPER_DIR "/";
    const char *name = strrchr(path, '/') + 1;
    size_t len = (size_t)(name - path);
    len = len > 1 ? len - 1 : len;
    if (len < sizeof(g_dir))
        memcpy(g_dir, path, len);
    if (ConnectFs(&g_fsd, FSD_SHM_DEFAULT) == ZUZU_OK && g_dir[0])
        g_current = ListPictures(name);
    if (g_count > 0) {
        Open(g_current);
    } else {
        for (size_t i = 0; i < sizeof(g_tools) / sizeof(g_tools[0]); i++)
            lv_obj_add_state(g_tools[i], LV_STATE_DISABLED);
        lv_label_set_text(g_message, "There are no pictures here.");
        Redraw();
    }
    RunLvWin();
    return 0;
}
