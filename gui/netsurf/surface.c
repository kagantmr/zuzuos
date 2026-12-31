/**
 * @file
 * @brief A libnsfb surface that draws into a wm window.
 *
 * Registered as the "zuzu" surface in the slot libnsfb keeps for Linux framebuffers, which sorts
 * before the RAM surface, so the framebuffer frontend picks it without being told.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "libnsfb.h"
#include "libnsfb_event.h"
#include "libnsfb_plot.h"
#include "nsfb.h"
#include "plot.h"
#include "surface.h"

#include <dev/hid.h>
#include <zgfx/win.h>
#include <zuzu/sbrk.h>
#include "zuzu_netsurf.h"
#include <zuzu/zuzu.h>

#define CONNECT_WAIT_MS 2000U
#define FRAME_TIMEOUT_MS 50U
#define INPUT_BATCH 16U
#define QUEUE_LEN 64U
#define WIN_BIT (1U << 0)
#define WIN_MIN_W 320
#define WIN_MIN_H 240
#define DESKTOP_MARGIN 64

/* Decoded images and JavaScript heaps outgrow the usual 32 MiB. */
const size_t zuzu_heap_reserve = 256U * 1024 * 1024;

typedef struct {
    WinConn conn;
    Win win;
    Handle event;
    bool open;
    int32_t ptr_x;
    int32_t ptr_y;
    bool ptr_moved;
    nsfb_event_t queue[QUEUE_LEN];
    uint32_t head;
    uint32_t tail;
} ZuzuSurface;

static const enum nsfb_key_code_e k_keys[] = {
    [HID_KEY_ENTER] = NSFB_KEY_RETURN,
    [HID_KEY_ESCAPE] = NSFB_KEY_ESCAPE,
    [HID_KEY_BACKSPACE] = NSFB_KEY_BACKSPACE,
    [HID_KEY_TAB] = NSFB_KEY_TAB,
    [HID_KEY_SPACE] = NSFB_KEY_SPACE,
    [HID_KEY_MINUS] = NSFB_KEY_MINUS,
    [HID_KEY_EQUAL] = NSFB_KEY_EQUALS,
    [HID_KEY_LBRACKET] = NSFB_KEY_LEFTBRACKET,
    [HID_KEY_RBRACKET] = NSFB_KEY_RIGHTBRACKET,
    [HID_KEY_BACKSLASH] = NSFB_KEY_BACKSLASH,
    [HID_KEY_SEMICOLON] = NSFB_KEY_SEMICOLON,
    [HID_KEY_APOSTROPHE] = NSFB_KEY_QUOTE,
    [HID_KEY_GRAVE] = NSFB_KEY_BACKQUOTE,
    [HID_KEY_COMMA] = NSFB_KEY_COMMA,
    [HID_KEY_PERIOD] = NSFB_KEY_PERIOD,
    [HID_KEY_SLASH] = NSFB_KEY_SLASH,
    [HID_KEY_F1] = NSFB_KEY_F1,
    [HID_KEY_F2] = NSFB_KEY_F2,
    [HID_KEY_F3] = NSFB_KEY_F3,
    [HID_KEY_F4] = NSFB_KEY_F4,
    [HID_KEY_F5] = NSFB_KEY_F5,
    [HID_KEY_F6] = NSFB_KEY_F6,
    [HID_KEY_F7] = NSFB_KEY_F7,
    [HID_KEY_F8] = NSFB_KEY_F8,
    [HID_KEY_F9] = NSFB_KEY_F9,
    [HID_KEY_INSERT] = NSFB_KEY_INSERT,
    [HID_KEY_HOME] = NSFB_KEY_HOME,
    [HID_KEY_PAGEUP] = NSFB_KEY_PAGEUP,
    [HID_KEY_DELETE] = NSFB_KEY_DELETE,
    [HID_KEY_END] = NSFB_KEY_END,
    [HID_KEY_PAGEDOWN] = NSFB_KEY_PAGEDOWN,
    [HID_KEY_RIGHT] = NSFB_KEY_RIGHT,
    [HID_KEY_LEFT] = NSFB_KEY_LEFT,
    [HID_KEY_DOWN] = NSFB_KEY_DOWN,
    [HID_KEY_UP] = NSFB_KEY_UP,
    [HID_KEY_KP_SLASH] = NSFB_KEY_KP_DIVIDE,
    [HID_KEY_KP_ASTERISK] = NSFB_KEY_KP_MULTIPLY,
    [HID_KEY_KP_MINUS] = NSFB_KEY_KP_MINUS,
    [HID_KEY_KP_PLUS] = NSFB_KEY_KP_PLUS,
    [HID_KEY_KP_ENTER] = NSFB_KEY_KP_ENTER,
    [HID_KEY_KP_1] = NSFB_KEY_KP1,
    [HID_KEY_KP_2] = NSFB_KEY_KP2,
    [HID_KEY_KP_3] = NSFB_KEY_KP3,
    [HID_KEY_KP_4] = NSFB_KEY_KP4,
    [HID_KEY_KP_5] = NSFB_KEY_KP5,
    [HID_KEY_KP_6] = NSFB_KEY_KP6,
    [HID_KEY_KP_7] = NSFB_KEY_KP7,
    [HID_KEY_KP_8] = NSFB_KEY_KP8,
    [HID_KEY_KP_9] = NSFB_KEY_KP9,
    [HID_KEY_KP_0] = NSFB_KEY_KP0,
    [HID_KEY_KP_PERIOD] = NSFB_KEY_KP_PERIOD,
    [HID_KEY_LCTRL] = NSFB_KEY_LCTRL,
    [HID_KEY_LSHIFT] = NSFB_KEY_LSHIFT,
    [HID_KEY_RCTRL] = NSFB_KEY_RCTRL,
    [HID_KEY_RSHIFT] = NSFB_KEY_RSHIFT,
};

static enum nsfb_key_code_e KeyCode(uint32_t usage)
{
    if (usage >= HID_KEY_A && usage <= HID_KEY_Z)
        return (enum nsfb_key_code_e)(NSFB_KEY_a + (usage - HID_KEY_A));
    if (usage >= HID_KEY_1 && usage <= HID_KEY_9)
        return (enum nsfb_key_code_e)(NSFB_KEY_1 + (usage - HID_KEY_1));
    if (usage == HID_KEY_0)
        return NSFB_KEY_0;
    if (usage < sizeof(k_keys) / sizeof(k_keys[0]))
        return k_keys[usage];
    return NSFB_KEY_UNKNOWN;
}

static void Push(ZuzuSurface *s, const nsfb_event_t *ev)
{
    if (s->head - s->tail == QUEUE_LEN)
        return;
    s->queue[s->head++ % QUEUE_LEN] = *ev;
}

static void FlushMotion(ZuzuSurface *s)
{
    if (!s->ptr_moved)
        return;
    s->ptr_moved = false;
    nsfb_event_t ev = {.type = NSFB_EVENT_MOVE_ABSOLUTE};
    ev.value.vector.x = s->ptr_x;
    ev.value.vector.y = s->ptr_y;
    Push(s, &ev);
}

static void Drain(ZuzuSurface *s)
{
    InputEvent in[INPUT_BATCH];
    uint32_t n;
    while ((n = ReadWindowInput(&s->win, in, INPUT_BATCH)) > 0) {
        for (uint32_t i = 0; i < n; i++) {
            nsfb_event_t ev = {0};
            switch (in[i].type) {
            case INPUT_EV_ABS:
                if (in[i].code == INPUT_ABS_X)
                    s->ptr_x = in[i].value;
                else if (in[i].code == INPUT_ABS_Y)
                    s->ptr_y = in[i].value;
                s->ptr_moved = true;
                break;
            case INPUT_EV_BTN:
                FlushMotion(s);
                ev.type = in[i].value ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP;
                ev.value.keycode = in[i].code == INPUT_BTN_RIGHT    ? NSFB_KEY_MOUSE_3
                                   : in[i].code == INPUT_BTN_MIDDLE ? NSFB_KEY_MOUSE_2
                                                                    : NSFB_KEY_MOUSE_1;
                Push(s, &ev);
                break;
            case INPUT_EV_KEY:
                FlushMotion(s);
                ev.type = in[i].value ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP;
                ev.value.keycode = KeyCode(in[i].code);
                if (ev.value.keycode != NSFB_KEY_UNKNOWN)
                    Push(s, &ev);
                break;
            case INPUT_EV_SYN:
                FlushMotion(s);
                break;
            default:
                break;
            }
        }
    }
    FlushMotion(s);
}

static bool Pop(ZuzuSurface *s, nsfb_event_t *ev)
{
    if (s->tail == s->head)
        return false;
    *ev = s->queue[s->tail++ % QUEUE_LEN];
    return true;
}

static int ZuzuDefaults(nsfb_t *nsfb)
{
    nsfb->width = 800;
    nsfb->height = 600;
    nsfb->format = NSFB_FMT_RGB565;
    select_plotters(nsfb);
    return 0;
}

static int ZuzuGeometry(nsfb_t *nsfb, int width, int height, enum nsfb_format_e format)
{
    (void)format;
    if (nsfb->surface_priv)
        return (width == nsfb->width && height == nsfb->height) ? 0 : -1;
    nsfb->width = width;
    nsfb->height = height;
    nsfb->format = NSFB_FMT_RGB565;
    select_plotters(nsfb);
    return 0;
}

static int ZuzuInitialise(nsfb_t *nsfb)
{
    if (nsfb->surface_priv)
        return -1;
    ZuzuSurface *s = calloc(1, sizeof(*s));
    if (!s)
        return -1;
    s->event = SysCreateEvent();
    if (s->event < 0 || ConnectWm(&s->conn, CONNECT_WAIT_MS) != ZUZU_OK) {
        free(s);
        return -1;
    }

    int max_w = (int)s->conn.screen_w - DESKTOP_MARGIN;
    int max_h = (int)s->conn.screen_h - DESKTOP_MARGIN;
    int w = nsfb->width < max_w ? nsfb->width : max_w;
    int h = nsfb->height < max_h ? nsfb->height : max_h;
    w = w < WIN_MIN_W ? WIN_MIN_W : w;
    h = h < WIN_MIN_H ? WIN_MIN_H : h;

    WinSpec spec = {
        .width = (uint32_t)w,
        .height = (uint32_t)h,
        .layer = WM_LAYER_NORMAL,
        .title = "NetSurf",
    };
    if (CreateWindow(&s->conn, &spec, s->event, WIN_BIT, &s->win) != ZUZU_OK) {
        free(s);
        return -1;
    }
    s->open = true;
    UseZuzuClipboard(&s->conn);

    nsfb->width = (int)s->win.width;
    nsfb->height = (int)s->win.height;
    nsfb->format = NSFB_FMT_RGB565;
    select_plotters(nsfb);
    nsfb->ptr = (uint8_t *)s->win.px;
    nsfb->linelen = (int)(s->win.width * sizeof(uint16_t));
    nsfb->surface_priv = s;
    return 0;
}

static int ZuzuFinalise(nsfb_t *nsfb)
{
    ZuzuSurface *s = nsfb->surface_priv;
    if (!s)
        return 0;
    if (s->open)
        CloseWindow(&s->win);
    nsfb->surface_priv = NULL;
    nsfb->ptr = NULL;
    free(s);
    return 0;
}

static bool ZuzuInput(nsfb_t *nsfb, nsfb_event_t *event, int timeout)
{
    ZuzuSurface *s = nsfb->surface_priv;
    if (!s)
        return false;
    Drain(s);
    if (Pop(s, event))
        return true;

    Duration wait = timeout < 0 ? TIMEOUT_INFINITE : (Duration)timeout;
    (void)WaitOnEvent(s->event, wait, WIN_BIT, false);
    if (GetWindowEvents(&s->win) & WM_EVT_CLOSE) {
        event->type = NSFB_EVENT_CONTROL;
        event->value.controlcode = NSFB_CONTROL_QUIT;
        return true;
    }
    Drain(s);
    return Pop(s, event);
}

static int ZuzuUpdate(nsfb_t *nsfb, nsfb_bbox_t *box)
{
    ZuzuSurface *s = nsfb->surface_priv;
    if (!s)
        return -1;
    int x0 = box->x0 < 0 ? 0 : box->x0;
    int y0 = box->y0 < 0 ? 0 : box->y0;
    int x1 = box->x1 > nsfb->width ? nsfb->width : box->x1;
    int y1 = box->y1 > nsfb->height ? nsfb->height : box->y1;
    if (x1 <= x0 || y1 <= y0)
        return 0;
    (void)PresentWindow(&s->win, x0, y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0),
                        FRAME_TIMEOUT_MS);
    return 0;
}

static const nsfb_surface_rtns_t k_zuzu_rtns = {
    .defaults = ZuzuDefaults,
    .initialise = ZuzuInitialise,
    .finalise = ZuzuFinalise,
    .input = ZuzuInput,
    .geometry = ZuzuGeometry,
    .update = ZuzuUpdate,
};

NSFB_SURFACE_DEF(zuzu, NSFB_SURFACE_LINUX, &k_zuzu_rtns)
