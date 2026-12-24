/**
 * @file
 * @brief Framebuffer console: a terminal on the whole screen.
 */

#include "fbcons.h"
#include <dev/keymap.h>
#include <msg/client.h>
#include <tty/client.h>
#include <util/vterm.h>
#include <zuzu/handle.h>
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

static const VTermOps g_term_ops = {
    .draw_cell = DrawCell, .clear_row = ClearRow, .scroll_up = ScrollUp};

#define KEY_BATCH 16

static bool Drain(void)
{
    uint8_t buf[64];
    bool any = false;
    ShmRingHdr *hdr = &g_tty.shm->down_hdr;

    ShowVTermCursor(&g_term, false);
    for (;;) {
        uint32_t n = PopShmRing(hdr, g_tty.shm->down_data, buf, sizeof(buf));
        if (n == 0)
            break;
        for (uint32_t i = 0; i < n; i++)
            FeedVTerm(&g_term, buf[i]);
        any = true;
    }
    ShowVTermCursor(&g_term, true);
    return any;
}

static bool ForwardKeys(void)
{
    bool any = false;
    InputEvent ev[KEY_BATCH];
    uint32_t n;
    while ((n = ReadDisplayInput(DisplayConn(), ev, KEY_BATCH)) > 0) {
        for (uint32_t i = 0; i < n; i++) {
            if (ev[i].type != INPUT_EV_KEY)
                continue;
            uint8_t seq[KEYMAP_MAX_SEQ];
            size_t len =
                FeedKeymap(&g_keymap, (uint8_t)ev[i].code, ev[i].value != 0, seq, sizeof(seq));
            if (len == 0)
                continue;
            if (PushShmRing(&g_tty.shm->up_hdr, g_tty.shm->up_data, seq, (uint32_t)len) != len)
                LOG_WARN(LOG_TAG, "tty input ring full, key dropped");
            any = true;
        }
    }
    return any;
}

static void OnGfx(void *ctx)
{
    (void)ctx;
    uint32_t events = GetDisplayEvents(DisplayConn());
    if (events & GFX_EVT_DEACTIVATE) {
        DisplaySetActive(false);
        InitKeymap(&g_keymap);
        (void)AckDisplayDeactivate(DisplayConn());
    }
    if (events & GFX_EVT_ACTIVATE) {
        DisplaySetActive(true);
        DisplayClear(DEFAULT_BG);
        RepaintVTerm(&g_term, true);
    }
    if ((events & GFX_EVT_INPUT) && ForwardKeys())
        NotifyTty(&g_tty);
}

static void OnTty(void *ctx)
{
    (void)ctx;
    if (Drain())
        NotifyTty(&g_tty);
}

static Err Start(void)
{
    TRY(InitLoop(&g_loop));
    TRY(DisplayInit(&g_loop, OnGfx));
    InitKeymap(&g_keymap);
    InitVTerm(&g_term, &g_term_ops, NULL, DisplayCols(), DisplayRows(), DEFAULT_FG, DEFAULT_BG);
    ShowVTermCursor(&g_term, true);
    TRY(OpenTty(&g_tty, &(TtySpec){.kind = TTY_KIND_PROVIDER,
                                   .name = ALIAS,
                                   .timeout = TIMEOUT_INFINITE,
                                   .loop = &g_loop,
                                   .on_bell = OnTty}));
    return SetTtyWinsz(&g_tty, DisplayCols(), DisplayRows());
}

int main(void)
{
    Err rc = Start();
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "cannot start: %s", StrToError(rc));
        return rc;
    }
    Handle ready;
    if (CreatePort(&ready) == ZUZU_OK)
        RegisterService("/svc/fbcons", ready);
    return RunLoop(&g_loop);
}
