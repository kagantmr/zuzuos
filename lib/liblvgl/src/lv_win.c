/**
 * @file
 * @brief LVGL display and input glue for a wm window.
 */

#define LV_CONF_INCLUDE_SIMPLE
#include "lvgl.h"

#include <dev/hid.h>
#include <dev/keymap.h>
#include <string.h>
#include <zgfx/lv_win.h>
#include <zgfx/zz_theme.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

#define CONNECT_WAIT_MS 5000
#define FRAME_TIMEOUT_MS 100
#define IDLE_MAX_MS 50
#define INPUT_BATCH 16
#define KEY_QUEUE 32
#define WIN_BIT (1U << 0)
#define DRAW_ROWS 64
#define EDIT_KEY 0x80000000U

static WinConn g_conn;
static Win g_win;
static Handle g_event = -1;
static LvWinWake g_wake[32];
static LvWinWake g_on_windows;
static LvWinWake g_on_theme;
static LvWinButton g_on_button;
static lv_area_t g_damage;
static bool g_has_damage;
static bool g_quit;

static lv_point_t g_ptr;
static bool g_ptr_down;
static KeymapState g_keymap;
static uint32_t g_key_of_usage[256];
static struct {
    uint32_t key;
    bool pressed;
} g_keys[KEY_QUEUE];
static uint32_t g_key_head;
static uint32_t g_key_tail;
static uint32_t g_last_key;

static uint32_t SpecialKey(uint8_t usage, bool shift)
{
    switch (usage) {
    case HID_KEY_ENTER:
    case HID_KEY_KP_ENTER:
        return LV_KEY_ENTER;
    case HID_KEY_ESCAPE:
        return LV_KEY_ESC;
    case HID_KEY_BACKSPACE:
        return LV_KEY_BACKSPACE;
    case HID_KEY_DELETE:
        return LV_KEY_DEL;
    case HID_KEY_TAB:
        return shift ? LV_KEY_PREV : LV_KEY_NEXT;
    case HID_KEY_UP:
        return LV_KEY_UP;
    case HID_KEY_DOWN:
        return LV_KEY_DOWN;
    case HID_KEY_LEFT:
        return LV_KEY_LEFT;
    case HID_KEY_RIGHT:
        return LV_KEY_RIGHT;
    case HID_KEY_HOME:
        return LV_KEY_HOME;
    case HID_KEY_END:
        return LV_KEY_END;
    default:
        return 0;
    }
}

static void QueueKey(uint32_t key, bool pressed)
{
    if (g_key_head - g_key_tail == KEY_QUEUE)
        return;
    g_keys[g_key_head % KEY_QUEUE].key = key;
    g_keys[g_key_head % KEY_QUEUE].pressed = pressed;
    g_key_head++;
}

static void OnKey(uint8_t usage, bool pressed)
{
    bool shift = (g_keymap.mods & (KEYMOD_LSHIFT | KEYMOD_RSHIFT)) != 0;
    uint8_t seq[KEYMAP_MAX_SEQ];
    size_t n = FeedKeymap(&g_keymap, usage, pressed, seq, sizeof(seq));
    if (!pressed) {
        if (g_key_of_usage[usage]) {
            QueueKey(g_key_of_usage[usage], false);
            g_key_of_usage[usage] = 0;
        }
        return;
    }
    if (g_keymap.mods & (KEYMOD_LCTRL | KEYMOD_RCTRL)) {
        if (usage == HID_KEY_A || usage == HID_KEY_C || usage == HID_KEY_V || usage == HID_KEY_X)
            QueueKey(EDIT_KEY | usage, true);
        return;
    }
    uint32_t key = SpecialKey(usage, shift);
    if (!key && n == 1 && seq[0] >= 0x20 && seq[0] < 0x7F)
        key = seq[0];
    if (!key)
        return;
    g_key_of_usage[usage] = key;
    QueueKey(key, true);
}

static size_t ByteOffset(const char *text, uint32_t chars)
{
    size_t i = 0;
    while (text[i] && chars > 0) {
        i++;
        while (((uint8_t)text[i] & 0xC0U) == 0x80U)
            i++;
        chars--;
    }
    return i;
}

static uint32_t CharCount(const char *text)
{
    uint32_t n = 0;
    for (; *text; text++)
        n += ((uint8_t)*text & 0xC0U) != 0x80U;
    return n;
}

static bool GetSelection(lv_obj_t *field, uint32_t *start, uint32_t *end)
{
    lv_obj_t *label = lv_textarea_get_label(field);
    *start = lv_label_get_text_selection_start(label);
    *end = lv_label_get_text_selection_end(label);
    if (*start == LV_DRAW_LABEL_NO_TXT_SEL || *end == LV_DRAW_LABEL_NO_TXT_SEL)
        return false;
    if (*start > *end) {
        uint32_t tmp = *start;
        *start = *end;
        *end = tmp;
    }
    return *start != *end;
}

static bool DeleteSelection(lv_obj_t *field)
{
    uint32_t start;
    uint32_t end;
    if (!GetSelection(field, &start, &end))
        return false;
    lv_textarea_set_cursor_pos(field, (int32_t)end);
    for (uint32_t i = start; i < end; i++)
        lv_textarea_delete_char(field);
    lv_textarea_clear_selection(field);
    return true;
}

static void Copy(lv_obj_t *field)
{
    uint32_t start;
    uint32_t end;
    if (lv_textarea_get_password_mode(field) || !GetSelection(field, &start, &end))
        return;
    const char *text = lv_textarea_get_text(field);
    size_t from = ByteOffset(text, start);
    (void)SetClipboard(&g_conn, text + from, ByteOffset(text, end) - from);
}

static void Paste(lv_obj_t *field)
{
    ClipboardText clip;
    if (GetClipboard(&g_conn, &clip) != ZUZU_OK)
        return;
    char *text = lv_malloc(clip.len + 1);
    if (text) {
        size_t n = 0;
        bool one_line = lv_textarea_get_one_line(field);
        for (size_t i = 0; i < clip.len; i++) {
            char c = clip.text[i];
            if (c == '\n' && one_line)
                break;
            if ((uint8_t)c >= 0x20 || c == '\n' || c == '\t')
                text[n++] = c;
        }
        text[n] = '\0';
        DeleteSelection(field);
        if (n > 0)
            lv_textarea_add_text(field, text);
        lv_free(text);
    }
    FreeClipboard(&clip);
}

static void Edit(lv_obj_t *field, uint32_t usage)
{
    switch (usage) {
    case HID_KEY_A: {
        lv_obj_t *label = lv_textarea_get_label(field);
        lv_label_set_text_selection_start(label, 0);
        lv_label_set_text_selection_end(label, CharCount(lv_textarea_get_text(field)));
        lv_obj_invalidate(field);
        break;
    }
    case HID_KEY_C:
        Copy(field);
        break;
    case HID_KEY_X:
        if (lv_textarea_get_password_mode(field))
            break;
        Copy(field);
        DeleteSelection(field);
        break;
    default:
        Paste(field);
        break;
    }
}

/** @brief Handles a key press that acts on a text field's selection. @return true if it is used
 * up. */
static bool FieldKey(lv_indev_t *indev, uint32_t key)
{
    lv_obj_t *field = lv_group_get_focused(lv_indev_get_group(indev));
    bool edit = (key & EDIT_KEY) != 0;
    if (!field || !lv_obj_check_type(field, &lv_textarea_class) ||
        lv_obj_has_state(field, LV_STATE_DISABLED))
        return edit;
    if (edit) {
        Edit(field, key & ~EDIT_KEY);
        return true;
    }
    if (key == LV_KEY_BACKSPACE || key == LV_KEY_DEL)
        return DeleteSelection(field);
    if (key >= 0x20)
        DeleteSelection(field);
    else
        lv_textarea_clear_selection(field);
    return false;
}

static void DrainInput(void)
{
    InputEvent ev[INPUT_BATCH];
    uint32_t n;
    while ((n = ReadWindowInput(&g_win, ev, INPUT_BATCH)) > 0) {
        for (uint32_t i = 0; i < n; i++) {
            if (ev[i].type == INPUT_EV_ABS && ev[i].code == INPUT_ABS_X)
                g_ptr.x = ev[i].value;
            else if (ev[i].type == INPUT_EV_ABS && ev[i].code == INPUT_ABS_Y)
                g_ptr.y = ev[i].value;
            else if (ev[i].type == INPUT_EV_BTN && ev[i].code == INPUT_BTN_LEFT)
                g_ptr_down = ev[i].value != 0;
            else if (ev[i].type == INPUT_EV_BTN && g_on_button)
                g_on_button(ev[i].code, ev[i].value != 0, g_ptr.x, g_ptr.y);
            else if (ev[i].type == INPUT_EV_KEY)
                OnKey((uint8_t)ev[i].code, ev[i].value != 0);
        }
    }
}

static void PointerRead(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    DrainInput();
    data->point = g_ptr;
    data->state = g_ptr_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void KeypadRead(lv_indev_t *indev, lv_indev_data_t *data)
{
    DrainInput();
    while (g_key_tail != g_key_head && g_keys[g_key_tail % KEY_QUEUE].pressed &&
           FieldKey(indev, g_keys[g_key_tail % KEY_QUEUE].key))
        g_key_tail++;
    if (g_key_tail == g_key_head) {
        data->key = g_last_key;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    uint32_t i = g_key_tail++ % KEY_QUEUE;
    g_last_key = g_keys[i].key;
    data->key = g_keys[i].key;
    data->state = g_keys[i].pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->continue_reading = g_key_tail != g_key_head;
}

/** @brief Copies what LVGL drew into the window, splitting colour and opacity. */
static void FlushCb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    const uint32_t *src = (const uint32_t *)px_map;
    int32_t w = lv_area_get_width(area);
    for (int32_t y = area->y1; y <= area->y2; y++) {
        size_t at = ((size_t)y * g_win.width) + (size_t)area->x1;
        uint16_t *px = g_win.px + at;
        uint8_t *alpha = g_win.alpha + at;
        for (int32_t x = 0; x < w; x++) {
            uint32_t c = src[x];
            px[x] = (uint16_t)(((c >> 8) & 0xF800U) | ((c >> 5) & 0x07E0U) | ((c >> 3) & 0x001FU));
            alpha[x] = (uint8_t)(c >> 24);
        }
        src += w;
    }
    if (!g_has_damage) {
        g_damage = *area;
        g_has_damage = true;
    } else {
        g_damage.x1 = LV_MIN(g_damage.x1, area->x1);
        g_damage.y1 = LV_MIN(g_damage.y1, area->y1);
        g_damage.x2 = LV_MAX(g_damage.x2, area->x2);
        g_damage.y2 = LV_MAX(g_damage.y2, area->y2);
    }
    if (lv_display_flush_is_last(disp)) {
        g_has_damage = false;
        (void)PresentWindow(&g_win, g_damage.x1, g_damage.y1,
                            (uint32_t)lv_area_get_width(&g_damage),
                            (uint32_t)lv_area_get_height(&g_damage), FRAME_TIMEOUT_MS);
    }
    lv_display_flush_ready(disp);
}

static uint32_t TickCb(void) { return (uint32_t)GetUptimeMs(); }

Err OpenLvWin(const WinSpec *spec)
{
    g_event = SysCreateEvent();
    if (g_event < 0)
        return (Err)g_event;
    Err rc = ConnectWm(&g_conn, CONNECT_WAIT_MS);
    if (rc != ZUZU_OK)
        return rc;
    WinSpec s = *spec;
    if (s.width == 0)
        s.width = g_conn.screen_w;
    if (s.height == 0)
        s.height = g_conn.screen_h;
    if (s.y < 0)
        s.y += (int32_t)g_conn.screen_h;
    s.alpha = true;
    rc = CreateWindow(&g_conn, &s, g_event, WIN_BIT, &g_win);
    if (rc != ZUZU_OK)
        return rc;

    lv_init();
    lv_tick_set_cb(TickCb);
    lv_display_t *disp = lv_display_create((int32_t)s.width, (int32_t)s.height);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_ARGB8888);
    uint32_t size = s.width * LV_MIN(s.height, DRAW_ROWS) * sizeof(uint32_t);
    void *buf = lv_malloc(size);
    if (!buf) {
        CloseWindow(&g_win);
        return ERR_NOMEM;
    }
    lv_display_set_buffers(disp, buf, NULL, size, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(disp, FlushCb);

    lv_indev_t *pointer = lv_indev_create();
    lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(pointer, PointerRead);

    InitKeymap(&g_keymap);
    lv_group_t *group = lv_group_create();
    lv_group_set_default(group);
    lv_indev_t *keypad = lv_indev_create();
    lv_indev_set_type(keypad, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(keypad, KeypadRead);
    lv_indev_set_group(keypad, group);

    Theme theme = *GetThemeAt(0);
    GetWmTheme(&g_conn, &theme);
    InitZzTheme(disp, &theme);
    return ZUZU_OK;
}

void SetLvWinWakeHandler(uint32_t bit, LvWinWake fn)
{
    if (bit >= LVWIN_FIRST_USER_BIT && bit < 32U)
        g_wake[bit] = fn;
}

void SetLvWinWindowsHandler(LvWinWake fn) { g_on_windows = fn; }

void SetLvWinButtonHandler(LvWinButton fn) { g_on_button = fn; }

void SetLvWinThemeHandler(LvWinWake fn) { g_on_theme = fn; }

static void ThemeChanged(void)
{
    Theme theme;
    if (GetWmTheme(&g_conn, &theme) != ZUZU_OK)
        return;
    SetZzTheme(&theme);
    if (g_on_theme)
        g_on_theme();
    lv_obj_invalidate(lv_screen_active());
}

void RunLvWin(void)
{
    for (;;) {
        uint32_t next = lv_timer_handler();
        Duration wait = (next == LV_NO_TIMER_READY || next > IDLE_MAX_MS) ? IDLE_MAX_MS : next;
        EventWaitResult w = WaitOnEvent(g_event, wait, 0, false);
        if (w.status != ZUZU_OK)
            continue;
        uint32_t events = (w.bits & WIN_BIT) ? GetWindowEvents(&g_win) : 0;
        if (g_quit || (events & WM_EVT_CLOSE))
            break;
        if (events & WM_EVT_THEME)
            ThemeChanged();
        if ((events & WM_EVT_WINDOWS) && g_on_windows)
            g_on_windows();
        for (uint32_t bit = LVWIN_FIRST_USER_BIT; bit < 32U; bit++) {
            if ((w.bits & (1U << bit)) && g_wake[bit])
                g_wake[bit]();
        }
    }
    CloseWindow(&g_win);
}

void QuitLvWin(void)
{
    g_quit = true;
    Signal(g_event, WIN_BIT, false);
}

Handle GetLvWinEvent(void) { return g_event; }

WinConn *GetLvWinConn(void) { return &g_conn; }

Win *GetLvWinWindow(void) { return &g_win; }
