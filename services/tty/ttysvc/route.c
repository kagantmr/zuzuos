/**
 * @file
 * @brief Moving bytes between consumers and providers, with the line discipline between them.
 *
 * A client can write anything in its page, so ttysvc keeps its own copy of every index it owns and
 * bounds the ones it reads.
 */

#include "ttysvc.h"
#include <string.h>

static uint32_t UpAvail(const Tty *s)
{
    uint32_t n = s->shm->up_hdr.head - s->up_tail;
    return n > TTY_RING_DATA_SIZE ? TTY_RING_DATA_SIZE : n;
}

static uint32_t DownFree(const Tty *s)
{
    uint32_t used = s->down_head - s->shm->down_hdr.tail;
    return used > TTY_RING_DATA_SIZE ? 0 : TTY_RING_DATA_SIZE - used;
}

static uint32_t ErrAvail(const Tty *s)
{
    uint32_t n = s->shm->err_hdr.head - s->err_tail;
    return n > TTY_ERR_DATA_SIZE ? TTY_ERR_DATA_SIZE : n;
}

static uint8_t ErrPeek(const Tty *s)
{
    return s->shm->err_data[s->err_tail & (TTY_ERR_DATA_SIZE - 1)];
}

static void ErrDrop(Tty *s)
{
    s->err_tail++;
    s->shm->err_hdr.tail = s->err_tail;
    s->dirty = true;
}

static uint8_t UpPeek(const Tty *s)
{
    return s->shm->up_data[s->up_tail & (TTY_RING_DATA_SIZE - 1)];
}

static void UpDrop(Tty *s)
{
    s->up_tail++;
    s->shm->up_hdr.tail = s->up_tail;
    s->dirty = true;
}

static void DownPush(Tty *s, uint8_t b)
{
    s->shm->down_data[s->down_head & (TTY_RING_DATA_SIZE - 1)] = b;
    s->down_head++;
    s->shm->down_hdr.head = s->down_head;
    s->dirty = true;
}

static Tty *OutputAt(const Endpoint *ep, int i)
{
    Tty *p = ep->providers[i];
    return p && (p->dir & TTY_DIR_OUT) ? p : NULL;
}

bool HasOutput(const Endpoint *ep)
{
    for (int i = 0; i < MAX_PROVIDERS; i++) {
        if (OutputAt(ep, i))
            return true;
    }
    return false;
}

/* Room for the slowest output provider: a byte is only taken from a program
 * or the keyboard once every display and UART can take it too. With no output
 * provider there is no room, so output waits for one. */
static uint32_t OutFree(const Endpoint *ep)
{
    uint32_t room = 0;
    bool any = false;
    for (int i = 0; i < MAX_PROVIDERS; i++) {
        Tty *o = OutputAt(ep, i);
        if (!o)
            continue;
        uint32_t f = DownFree(o);
        room = any && room < f ? room : f;
        any = true;
    }
    return room;
}

static void OutPush(const Endpoint *ep, uint8_t b)
{
    for (int i = 0; i < MAX_PROVIDERS; i++) {
        Tty *o = OutputAt(ep, i);
        if (o)
            DownPush(o, b);
    }
}

static void OutPushStr(const Endpoint *ep, const char *str)
{
    while (*str)
        OutPush(ep, (uint8_t)*str++);
}

static bool IsPrintable(uint8_t c) { return c >= 0x20 && c < 0x7F; }

static bool OnlcrOn(uint32_t mode) { return (mode & TTY_OPOST) && (mode & TTY_ONLCR); }

static uint32_t EchoCost(uint32_t mode, uint8_t c)
{
    return (c == '\n' && OnlcrOn(mode)) ? 2U : 1U;
}

static void EchoByte(const Endpoint *ep, uint32_t mode, uint8_t c)
{
    if (c == '\n' && OnlcrOn(mode))
        OutPush(ep, '\r');
    OutPush(ep, c);
}

/* One typed byte from an input provider through the foreground consumer's
 * filter. Returns false if it cannot be handled yet (a ring is full); the
 * byte then stays in the provider's up ring and is retried next pass. */
static bool ProcessInboundOne(Tty *f, const Endpoint *ep, uint8_t c)
{
    uint32_t m = f->mode;
    bool echo = (m & TTY_ECHO) != 0 && HasOutput(ep);
    uint32_t room = OutFree(ep);

    if ((m & TTY_ICRNL) && c == '\r')
        c = '\n';

    if ((m & TTY_ISIG) && c == 0x03) { /* ^C: flag only, ttysvc never kills anything */
        if (echo && room < 4)
            return false;
        f->shm->down_ctl.intr_seq++;
        f->line_len = 0;
        f->dirty = true;
        if (echo) {
            OutPush(ep, '^');
            OutPush(ep, 'C');
            EchoByte(ep, m, '\n');
        }
        return true;
    }

    if (!(m & TTY_ICANON)) {
        if (DownFree(f) < 1 || (echo && room < EchoCost(m, c)))
            return false;
        DownPush(f, c);
        if (echo)
            EchoByte(ep, m, c);
        return true;
    }

    switch (c) {
    case '\n':
        if (DownFree(f) < f->line_len + 1U || (echo && room < EchoCost(m, '\n')))
            return false;
        for (uint32_t i = 0; i < f->line_len; i++)
            DownPush(f, (uint8_t)f->line[i]);
        DownPush(f, '\n');
        f->line_len = 0;
        if (echo)
            EchoByte(ep, m, '\n');
        return true;
    case 0x04: /* ^D */
        if (f->line_len == 0 && f->shm->down_ctl.eof_ack == f->eof_seq) {
            f->shm->down_ctl.eof_pos = f->down_head;
            f->shm->down_ctl.eof_seq = ++f->eof_seq;
            f->dirty = true;
        }
        return true; /* ^D mid-line is dropped */
    case 0x08:
    case 0x7F:
        if (f->line_len == 0)
            return true;
        if (echo && room < 3)
            return false;
        f->line_len--;
        if (echo)
            OutPushStr(ep, "\b \b");
        return true;
    case 0x15: /* ^U */
    case 0x17: /* ^W */
    {
        uint32_t keep = 0;
        if (c == 0x17) {
            keep = f->line_len;
            while (keep > 0 && f->line[keep - 1] == ' ')
                keep--;
            while (keep > 0 && f->line[keep - 1] != ' ')
                keep--;
        }
        uint32_t erase = f->line_len - keep;
        if (echo && room < 3 * erase)
            return false;
        f->line_len = keep;
        if (echo) {
            for (uint32_t i = 0; i < erase; i++)
                OutPushStr(ep, "\b \b");
        }
        return true;
    }
    default:
        if (!IsPrintable(c) || f->line_len >= LINE_MAX_LEN - 1)
            return true;
        if (echo && room < 1)
            return false;
        f->line[f->line_len++] = (char)c;
        if (echo)
            OutPush(ep, c);
        return true;
    }
}

/* ^C reaches every other consumer of the endpoint that has ISIG set, so a
 * program that is running (and not the one reading) is interrupted too. */
static void InterruptOthers(const Endpoint *ep, const Tty *fg)
{
    for (Tty *s = NULL; (s = NextConsumer(ep, s)) != NULL;) {
        if (s == fg || !(s->mode & TTY_ISIG))
            continue;
        s->shm->down_ctl.intr_seq++;
        s->line_len = 0;
        s->dirty = true;
    }
}

static bool ProcessInbound(Tty *f, const Endpoint *ep, uint8_t c)
{
    bool ok = ProcessInboundOne(f, ep, c);
    if (ok && c == 0x03 && (f->mode & TTY_ISIG))
        InterruptOthers(ep, f);
    return ok;
}

/* With nobody reading, typed bytes wait for the next reader, except that a ^C
 * still interrupts every session on the endpoint and takes the bytes before it. */
static void RouteUnread(Tty *p, const Endpoint *ep)
{
    uint32_t avail = UpAvail(p);
    for (uint32_t i = 0; i < avail; i++) {
        if (p->shm->up_data[(p->up_tail + i) & (TTY_RING_DATA_SIZE - 1)] != 0x03)
            continue;
        for (uint32_t k = 0; k <= i; k++)
            UpDrop(p);
        InterruptOthers(ep, NULL);
        if (HasOutput(ep) && OutFree(ep) >= 4)
            OutPushStr(ep, "^C\r\n");
        return;
    }
}

void RouteInbound(Tty *p, Tty *f, const Endpoint *ep)
{
    if (!f) {
        RouteUnread(p, ep);
        return;
    }
    while (UpAvail(p) > 0) {
        if (!ProcessInbound(f, ep, UpPeek(p)))
            break;
        UpDrop(p);
    }
}

/* Output reaches the display from stdout and stderr alike; stderr goes first so an error is
 * not stuck behind a long stretch of stdout. */
void RouteOutbound(Tty *f, const Endpoint *ep)
{
    bool onlcr = OnlcrOn(f->mode);
    while (ErrAvail(f) > 0) {
        uint8_t c = ErrPeek(f);
        bool crlf = onlcr && c == '\n';
        if (OutFree(ep) < (crlf ? 2U : 1U))
            return;
        if (crlf)
            OutPush(ep, '\r');
        OutPush(ep, c);
        ErrDrop(f);
    }
    while (UpAvail(f) > 0) {
        uint8_t c = UpPeek(f);
        bool crlf = onlcr && c == '\n';
        if (OutFree(ep) < (crlf ? 2U : 1U))
            break;
        if (crlf)
            OutPush(ep, '\r');
        OutPush(ep, c);
        UpDrop(f);
    }
}
