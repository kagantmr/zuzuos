/**
 * @file
 * @brief Client side of ttysvc.
 */

#include <string.h>
#include <tty/client.h>

Err OpenTty(TtyConn *c, const TtySpec *spec)
{
    *c = (TtyConn){0};
    TtyStartRequest req = {.op = SESSION_START, .kind = spec->kind, .flags = spec->flags};
    if (spec->name) {
        size_t n = strlen(spec->name);
        if (n >= TTY_NAME_MAX)
            return ERR_OVERFLOW;
        memcpy(req.name, spec->name, n);
    }
    TtyStartReply rep;
    CallSpec start = {.req = &req, .req_len = sizeof(req), .rep = &rep, .rep_size = sizeof(rep)};
    TRY(OpenConnection(&c->conn, &(ConnSpec){.service = TTY_SERVICE,
                                             .timeout = spec->timeout,
                                             .shm_size = sizeof(TtyShm),
                                             .start = &start,
                                             .loop = spec->loop,
                                             .on_bell = spec->on_bell,
                                             .ctx = spec->ctx,
                                             .event = spec->loop ? NULL : &spec->event,
                                             .event_bits = spec->event_bits}));
    c->shm = c->conn.shm.ptr;
    c->event = spec->event;
    c->event_bits = spec->event_bits;
    memcpy(c->name, rep.name, TTY_NAME_MAX);
    c->name[TTY_NAME_MAX - 1] = '\0';
    return ZUZU_OK;
}

Err NotifyTty(const TtyConn *c) { return NotifyConnection(&c->conn); }

Err SetTtyMode(const TtyConn *c, uint32_t mode)
{
    TtyModeRequest req = {.op = TTY_SETMODE, .mode = mode};
    return CallService(c->conn.port, &req, sizeof(req), NULL, 0);
}

Err GetTtyMode(const TtyConn *c, uint32_t *mode)
{
    ProtoRequest req = {.op = TTY_GETMODE};
    TtyModeReply rep;
    TRY(CallService(c->conn.port, &req, sizeof(req), &rep, sizeof(rep)));
    *mode = rep.mode;
    return ZUZU_OK;
}

Err FocusTty(const TtyConn *c)
{
    ProtoRequest req = {.op = TTY_FOCUS};
    return CallService(c->conn.port, &req, sizeof(req), NULL, 0);
}

Err SetTtyWinsz(const TtyConn *c, uint32_t cols, uint32_t rows)
{
    TtyWinszRequest req = {.op = TTY_SETWINSZ, .cols = cols, .rows = rows};
    return CallService(c->conn.port, &req, sizeof(req), NULL, 0);
}

Err GetTtyWinsz(const TtyConn *c, uint32_t *cols, uint32_t *rows)
{
    ProtoRequest req = {.op = TTY_GETWINSZ};
    TtyWinszReply rep;
    TRY(CallService(c->conn.port, &req, sizeof(req), &rep, sizeof(rep)));
    *cols = rep.cols;
    *rows = rep.rows;
    return ZUZU_OK;
}

void GetTtyPipes(const TtyConn *c, PipeEnd *in, PipeEnd *out, PipeEnd *err)
{
    TtyShm *s = c->shm;
    InitPipeView(in, PIPE_READER, &s->down_hdr, &s->down_ctl, s->down_data, TTY_RING_DATA_SIZE,
                 c->event, c->event_bits, c->conn.bell, c->conn.bell_bits);
    InitPipeView(out, PIPE_WRITER, &s->up_hdr, &s->up_ctl, s->up_data, TTY_RING_DATA_SIZE, c->event,
                 c->event_bits, c->conn.bell, c->conn.bell_bits);
    InitPipeView(err, PIPE_WRITER, &s->err_hdr, &s->err_ctl, s->err_data, TTY_ERR_DATA_SIZE,
                 c->event, c->event_bits, c->conn.bell, c->conn.bell_bits);
}

void CloseTty(TtyConn *c)
{
    CloseConnection(&c->conn);
    c->shm = NULL;
}
