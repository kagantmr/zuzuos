/**
 * @file
 * @brief Framebuffer console: a terminal on the whole screen.
 */

#include "fbcons.h"
#include <dev/keymap.h>
#include <tty/client.h>
#include <util/vterm.h>
#include <zuzu/handle.h>
#include <zuzu/service.h>
#include <zuzu/shm_ring.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "fbcons"
#include <util/log.h>

#define ALIAS "fbcons"

static Loop g_loop;
static TtyConn g_tty;
static KeymapState g_keymap;
static VTerm g_term;

static void DrawCell(void *ctx, uint32_t col, uint32_t row, char ch, uint16_t fg, uint16_t bg)
{
    (void)ctx;
    DisplayDrawCell(col, row, ch, fg, bg);
}

static void ClearRow(void *ctx, uint32_t row, uint16_t color)
{
    (void)ctx;
    DisplayClearRow(row, color);
}

static void ScrollUp(void *ctx, uint16_t color)
{
    (void)ctx;
    DisplayScrollUp(color);
}

static const VTermOps g_term_ops = {.draw_cell = DrawCell, .clear_row = ClearRow, .scroll_up = ScrollUp};

#define KEY_BATCH 16

static bool Drain(void)
{
    uint8_t buf[64];
    bool any = false;
    ShmRingHdr *hdr = &g_tty.shm->down_hdr;

    VTermShowCursor(&g_term, false);
    for (;;) {
        uint32_t n = ShmRingPop(hdr, g_tty.shm->down_data, buf, sizeof(buf));
        if (n == 0)
            break;
        for (uint32_t i = 0; i < n; i++)
            VTermFeed(&g_term, buf[i]);
        any = true;
    }
    VTermShowCursor(&g_term, true);
    return any;
}

static bool ForwardKeys(void)
{
    bool any = false;
    InputEvent ev[KEY_BATCH];
    uint32_t n;
    while ((n = GfxReadInput(DisplayConn(), ev, KEY_BATCH)) > 0) {
        for (uint32_t i = 0; i < n; i++) {
            if (ev[i].type != INPUT_EV_KEY)
                continue;
            uint8_t seq[KEYMAP_MAX_SEQ];
            size_t len = KeymapFeed(&g_keymap, (uint8_t)ev[i].code, ev[i].value != 0, seq,
                                    sizeof(seq));
            if (len == 0)
                continue;
            if (ShmRingPush(&g_tty.shm->up_hdr, g_tty.shm->up_data, seq, (uint32_t)len) != len)
                LOG_WARN(LOG_TAG, "tty input ring full, key dropped");
            any = true;
        }
    }
    return any;
}

static void OnGfx(void *ctx)
{
    (void)ctx;
    uint32_t events = GfxEvents(DisplayConn());
    if (events & GFX_EVT_DEACTIVATE) {
        DisplaySetActive(false);
        KeymapInit(&g_keymap);
        (void)GfxDeactivated(DisplayConn());
    }
    if (events & GFX_EVT_ACTIVATE) {
        DisplaySetActive(true);
        DisplayClear(DEFAULT_BG);
        VTermRepaint(&g_term, true);
    }
    if ((events & GFX_EVT_INPUT) && ForwardKeys())
        TtyRing(&g_tty);
}

static void OnTty(void *ctx)
{
    (void)ctx;
    if (Drain())
        TtyRing(&g_tty);
}

static Err Start(void)
{
    TRY(LoopInit(&g_loop));
    TRY(DisplayInit(&g_loop, OnGfx));
    KeymapInit(&g_keymap);
    VTermInit(&g_term, &g_term_ops, NULL, DisplayCols(), DisplayRows(), DEFAULT_FG, DEFAULT_BG);
    VTermShowCursor(&g_term, true);
    TRY(TtyOpen(&g_tty, &(TtySpec){.kind = TTY_KIND_PROVIDER,
                                   .name = ALIAS,
                                   .timeout = TIMEOUT_INFINITE,
                                   .loop = &g_loop,
                                   .on_bell = OnTty}));
    return TtySetWinsz(&g_tty, DisplayCols(), DisplayRows());
}

int main(void)
{
    Err rc = Start();
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "cannot start: %s", StrToError(rc));
        return rc;
    }
    Handle ready;
    if (PortNew(&ready) == ZUZU_OK)
        RegisterService("/svc/fbcons", ready);
    return LoopRun(&g_loop);
}
