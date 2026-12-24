/**
 * @file
 * @brief Client side of the window manager protocol.
 */

#include <gfx/input.h>
#include <string.h>
#include <zgfx/win.h>
#include <zuzu/handle.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

/**
 * @brief Sends a request with a text.
 *
 * @param[in] port Port to call.
 * @param[in] op   Op.
 * @param[in] text The text; cut if it is too long.
 * @return ZUZU_OK, or an error code.
 */
static Err CallText(Handle port, uint32_t op, const char *text)
{
    WmTextRequest req = {.op = op};
    strncpy(req.text, text, WM_TEXT_MAX - 1);
    return CallMsg(port, &req, sizeof(req), NULL, 0);
}

/**
 * @brief Sends a request that names a window.
 *
 * @param[in] conn Connection.
 * @param[in] op   Op.
 * @param[in] id   The window.
 * @return ZUZU_OK, or an error code.
 */
static Err CallId(const WinConn *conn, uint32_t op, uint32_t id)
{
    WmIdRequest req = {.op = op, .id = id};
    return CallMsg(conn->port, &req, sizeof(req), NULL, 0);
}

/**
 * @brief Sends a request that is only an op.
 *
 * @param[in]  conn     Connection.
 * @param[in]  op       Op.
 * @param[out] rep      Receives the reply; NULL to look at the status only.
 * @param[in]  rep_size Its size.
 * @return ZUZU_OK, or an error code.
 */
static Err CallOp(const WinConn *conn, uint32_t op, void *rep, uint32_t rep_size)
{
    ProtoRequest req = {.op = op};
    return CallMsg(conn->port, &req, sizeof(req), rep, rep_size);
}

Err WinConnect(WinConn *conn, uint32_t wait_ms)
{
    *conn = (WinConn){.port = HANDLE_NONE};
    TRY(ServiceFind(WM_SERVICE, wait_ms, &conn->port));
    WmInfoReply info;
    Err rc = CallOp(conn, WM_INFO, &info, sizeof(info));
    if (rc != ZUZU_OK) {
        HandleDrop(&conn->port);
        return rc;
    }
    conn->screen_w = info.width;
    conn->screen_h = info.height;
    return ZUZU_OK;
}

Err WinCreate(const WinConn *conn, const WinSpec *spec, Handle event, uint32_t bits, Win *win)
{
    *win = (Win){0};
    if (spec->width == 0 || spec->height == 0 || spec->width > conn->screen_w ||
        spec->height > conn->screen_h)
        return ERR_BADARG;
    WmStartRequest req = {.op = SESSION_START,
                          .layer = spec->layer,
                          .x = spec->x,
                          .y = spec->y,
                          .width = spec->width,
                          .height = spec->height};
    if (spec->title)
        strncpy(req.title, spec->title, WM_TEXT_MAX - 1);
    WmStartReply rep;
    CallSpec start = {.req = &req, .req_len = sizeof(req), .rep = &rep, .rep_size = sizeof(rep)};
    size_t pixels = (size_t)spec->width * spec->height * sizeof(uint16_t);
    TRY(ConnOpen(&win->conn, &(ConnSpec){.service = WM_SERVICE,
                                         .shm_size = WM_PIXELS_OFFSET + pixels,
                                         .start = &start,
                                         .event = &event,
                                         .event_bits = bits}));
    win->shm = win->conn.shm.ptr;
    win->px = (uint16_t *)((uint8_t *)win->conn.shm.ptr + WM_PIXELS_OFFSET);
    win->event = event;
    win->bits = bits;
    win->id = rep.id;
    win->width = spec->width;
    win->height = spec->height;
    return ZUZU_OK;
}

uint32_t WinEvents(const Win *win)
{
    return win->shm ? __atomic_exchange_n(&win->shm->events, 0, __ATOMIC_ACQUIRE) : 0;
}

Err WinDamage(const Win *win, int32_t x, int32_t y, uint32_t width, uint32_t height)
{
    WmDamageRequest req = {.op = WM_DAMAGE, .x = x, .y = y, .width = width, .height = height};
    return CallMsg(win->conn.port, &req, sizeof(req), NULL, 0);
}

Err WinPresent(const Win *win, int32_t x, int32_t y, uint32_t width, uint32_t height,
               Duration timeout)
{
    volatile uint32_t *events = &win->shm->events;
    __atomic_fetch_and(events, ~WM_EVT_FRAME, __ATOMIC_ACQ_REL);
    TRY(WinDamage(win, x, y, width, height));

    uint64_t start = UptimeMs();
    Err rc = ZUZU_OK;
    while (!(__atomic_fetch_and(events, ~WM_EVT_FRAME, __ATOMIC_ACQ_REL) & WM_EVT_FRAME)) {
        uint64_t waited = UptimeMs() - start;
        if (waited >= timeout) {
            rc = ERR_TIMEOUT;
            break;
        }
        (void)WaitOnEvent(win->event, (Duration)(timeout - waited), win->bits, false);
    }
    /* The wait may have used up the signal for another event. */
    if (*events)
        (void)Signal(win->event, win->bits, false);
    return rc;
}

Err WinSetTitle(const Win *win, const char *title)
{
    return CallText(win->conn.port, WM_SET_TITLE, title);
}

void WinClose(Win *win)
{
    ConnClose(&win->conn);
    *win = (Win){0};
}

uint32_t WinReadInput(const Win *win, InputEvent *out, uint32_t max)
{
    return win->shm ? InputRingRead(&win->shm->input, out, max) : 0;
}

Err WinList(const WinConn *conn, WmList *out) { return CallOp(conn, WM_LIST, out, sizeof(*out)); }

Err WinFocusId(const WinConn *conn, uint32_t id) { return CallId(conn, WM_FOCUS, id); }

Err WinMinimizeId(const WinConn *conn, uint32_t id) { return CallId(conn, WM_MINIMIZE, id); }

Err WinBootStatus(const WinConn *conn, const char *text)
{
    return CallText(conn->port, WM_BOOT_STATUS, text);
}

Err WinBootDone(const WinConn *conn) { return CallOp(conn, WM_BOOT_DONE, NULL, 0); }

Err WinGetTheme(const WinConn *conn, Theme *theme)
{
    WmThemeReply rep;
    TRY(CallOp(conn, WM_GET_THEME, &rep, sizeof(rep)));
    *theme = rep.theme;
    return ZUZU_OK;
}

Err WinSetTheme(const WinConn *conn, const char *name)
{
    return CallText(conn->port, WM_SET_THEME, name);
}
