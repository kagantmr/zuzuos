/**
 * @file
 * @brief Input: tracks the pointer and the VT hotkeys, and passes events to the active client.
 */

#include "gfxsvc.h"
#include <dev/hid.h>
#include <stddef.h>
#include <zuzu/uptime.h>

#define MOD_CTRL_L (1U << 0)
#define MOD_CTRL_R (1U << 1)
#define MOD_ALT_L (1U << 2)
#define MOD_ALT_R (1U << 3)

/** @brief The pointer and keyboard as last seen. */
typedef struct {
    bool placed;    /**< The pointer has a position. */
    bool moved;     /**< It moved in the current report. */
    int32_t x;      /**< Column. */
    int32_t y;      /**< Row. */
    uint32_t mods;  /**< MOD_* bits held down. */
    bool delivered; /**< The active client got events it has not been told of. */
} Pointer;

static Pointer g_input;

static void Deliver(uint16_t type, uint16_t code, int32_t value, uint32_t time_ms)
{
    if (g_switch_to != NO_VT || g_active == NO_VT)
        return;
    InputEvent ev = {.type = type, .code = code, .value = value, .time_ms = time_ms};
    if (WriteInput(&g_vts[g_active]->input, &ev))
        g_input.delivered = true;
}

static void PlacePointer(void)
{
    if (g_input.placed)
        return;
    g_input.x = (int32_t)(DisplayMode()->width / 2U);
    g_input.y = (int32_t)(DisplayMode()->height / 2U);
    g_input.placed = true;
}

/** @brief Raises GFX_EVT_INPUT if the active client got anything. */
static void Announce(void)
{
    if (!g_input.delivered)
        return;
    g_input.delivered = false;
    ClientSignal(g_active, GFX_EVT_INPUT);
}

void InputShowPointer(void)
{
    PlacePointer();
    uint32_t now = (uint32_t)GetUptimeMs();
    Deliver(INPUT_EV_ABS, INPUT_ABS_X, g_input.x, now);
    Deliver(INPUT_EV_ABS, INPUT_ABS_Y, g_input.y, now);
    Deliver(INPUT_EV_SYN, 0, 0, now);
    Announce();
}

static int32_t ClampAxis(int32_t v, uint32_t size)
{
    if (v < 0)
        return 0;
    if (v >= (int32_t)size)
        return (int32_t)size - 1;
    return v;
}

static uint32_t ModBit(uint16_t usage)
{
    switch (usage) {
    case HID_KEY_LCTRL:
        return MOD_CTRL_L;
    case HID_KEY_RCTRL:
        return MOD_CTRL_R;
    case HID_KEY_LALT:
        return MOD_ALT_L;
    case HID_KEY_RALT:
        return MOD_ALT_R;
    default:
        return 0;
    }
}

static bool IsHotkey(const InputEvent *ev)
{
    bool ctrl = (g_input.mods & (MOD_CTRL_L | MOD_CTRL_R)) != 0;
    bool alt = (g_input.mods & (MOD_ALT_L | MOD_ALT_R)) != 0;
    return ctrl && alt && ev->code >= HID_KEY_F1 && ev->code < HID_KEY_F1 + GFX_MAX_VTS;
}

static void RouteEvent(const InputEvent *ev)
{
    switch (ev->type) {
    case INPUT_EV_KEY: {
        uint32_t bit = ModBit(ev->code);
        if (bit)
            g_input.mods = ev->value ? (g_input.mods | bit) : (g_input.mods & ~bit);
        if (IsHotkey(ev)) {
            if (ev->value)
                (void)StartSwitch((uint32_t)(ev->code - HID_KEY_F1));
            return;
        }
        Deliver(ev->type, ev->code, ev->value, ev->time_ms);
        break;
    }
    case INPUT_EV_REL:
        PlacePointer();
        if (ev->code == INPUT_REL_X)
            g_input.x = ClampAxis(g_input.x + ev->value, DisplayMode()->width);
        else if (ev->code == INPUT_REL_Y)
            g_input.y = ClampAxis(g_input.y + ev->value, DisplayMode()->height);
        g_input.moved = true;
        break;
    case INPUT_EV_BTN:
        Deliver(ev->type, ev->code, ev->value, ev->time_ms);
        break;
    case INPUT_EV_SYN:
        if (g_input.moved) {
            Deliver(INPUT_EV_ABS, INPUT_ABS_X, g_input.x, ev->time_ms);
            Deliver(INPUT_EV_ABS, INPUT_ABS_Y, g_input.y, ev->time_ms);
            g_input.moved = false;
        }
        Deliver(INPUT_EV_SYN, 0, 0, ev->time_ms);
        break;
    default:
        break;
    }
}

Err OnInputPush(Request *r, const void *msg)
{
    const InputPushRequest *req = msg;
    uint32_t sent = (r->len - (uint32_t)offsetof(InputPushRequest, ev)) / sizeof(InputEvent);
    if (req->count > sent || req->count > INPUT_PUSH_MAX)
        return ERR_BADARG;
    if (!DisplayMode())
        return ERR_NOENT;
    for (uint32_t i = 0; i < req->count; i++)
        RouteEvent(&req->ev[i]);
    Announce();
    return ZUZU_OK;
}
