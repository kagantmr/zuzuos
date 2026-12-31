/**
 * @file
 * @brief The window manager: composes windows onto one virtual terminal.
 */

#include "wm.h"

#include <gfx/client.h>
#include <zuzu/uptime.h>

#define LOG_TAG "wm"
#include <util/log.h>

#define SPLASH_FRAME_MS 33
#define ANIM_FRAME_MS 16
#define DISPLAY_WAIT_MS 5000
#define INPUT_BATCH 16

int32_t g_screen_w;
int32_t g_screen_h;

static Loop g_loop;
static LoopTimer g_splash_timer;
static LoopTimer g_anim_timer;
static bool g_anim_armed;
static GfxConn g_gfx;
static bool g_active;

static void DrainInput(void)
{
    InputEvent ev[INPUT_BATCH];
    uint32_t n;
    int32_t x = -1;
    int32_t y = -1;
    while ((n = ReadDisplayInput(&g_gfx, ev, INPUT_BATCH)) > 0) {
        for (uint32_t i = 0; i < n; i++) {
            if (g_booting)
                continue;
            switch (ev[i].type) {
            case INPUT_EV_ABS:
                if (ev[i].code == INPUT_ABS_X)
                    x = ev[i].value;
                else if (ev[i].code == INPUT_ABS_Y)
                    y = ev[i].value;
                break;
            case INPUT_EV_SYN:
                if (x >= 0 || y >= 0) {
                    InputPointer(x >= 0 ? x : 0, y >= 0 ? y : 0);
                    CursorMove(x >= 0 ? x : 0, y >= 0 ? y : 0, g_active);
                }
                break;
            case INPUT_EV_BTN:
                InputButton(ev[i].code, ev[i].value != 0);
                break;
            case INPUT_EV_KEY:
                InputKey(ev[i].code, ev[i].value != 0);
                break;
            default:
                break;
            }
        }
    }
    if (!g_booting)
        InputSync();
}

static void OnGfx(void *ctx)
{
    (void)ctx;
    uint32_t events = GetDisplayEvents(&g_gfx);
    if (events & GFX_EVT_DEACTIVATE) {
        g_active = false;
        (void)AckDisplayDeactivate(&g_gfx);
    }
    if (events & GFX_EVT_ACTIVATE) {
        g_active = true;
        DamageAll();
    }
    if (events & GFX_EVT_INPUT)
        DrainInput();
}

static void OnSplashFrame(void *ctx)
{
    (void)ctx;
    if (SplashTick(GetUptimeMs()))
        SetLoopTimer(&g_loop, &g_splash_timer, SPLASH_FRAME_MS, OnSplashFrame, NULL);
}

static void SignalFrames(void)
{
    for (int i = 0; i < (int)WM_MAX_WINDOWS; i++) {
        if (g_win[i].used && g_win[i].frame_due) {
            g_win[i].frame_due = false;
            WinSignal(i, WM_EVT_FRAME);
        }
    }
}

static void OnAnimFrame(void *ctx)
{
    (void)ctx;
    g_anim_armed = false;
    AnimTick();
}

static void Compose(void *ctx)
{
    (void)ctx;
    if (!g_anim_armed && AnimRunning()) {
        g_anim_armed = true;
        SetLoopTimer(&g_loop, &g_anim_timer, ANIM_FRAME_MS, OnAnimFrame, NULL);
    }
    if (!ComposeDirty())
        return;
    ComposeFlush(g_active);
    SignalFrames();
}

static Err Start(void)
{
    TRY(InitLoop(&g_loop));
    TRY(OpenDisplay(&g_gfx,
                    &(GfxSpec){.timeout = DISPLAY_WAIT_MS, .loop = &g_loop, .on_bell = OnGfx}));
    const GfxMode *mode = &g_gfx.info.mode;
    if (mode->format != GFX_FMT_RGB565)
        return ERR_NOSYS;
    g_active = g_gfx.info.active != 0;
    g_screen_w = (int32_t)mode->width;
    g_screen_h = (int32_t)mode->height;
    LOG_INFO(LOG_TAG, "%dx%d on vt%u", (int)g_screen_w, (int)g_screen_h, (unsigned)g_gfx.info.vt);

    ComposeInit(g_gfx.fb.ptr, mode->stride / sizeof(uint16_t));
    TRY(WmServe(&g_loop));
    SetLoopPassHandler(&g_loop, Compose, NULL);
    SplashStart(GetUptimeMs());
    OnSplashFrame(NULL);
    if (!g_active)
        (void)SwitchDisplay(g_gfx.info.vt);
    return ZUZU_OK;
}

int main(void)
{
    Err rc = Start();
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "cannot start: %s", StrToError(rc));
        return rc;
    }
    LOG_INFO(LOG_TAG, "serving " WM_SERVICE);
    return RunLoop(&g_loop);
}
