/**
 * @file
 * @brief Input events: sending them and the rings they travel in.
 */

#include <gfx/input.h>
#include <msg/client.h>
#include <string.h>
#include <zuzu/handle.h>
#include <zuzu/uptime.h>

void FlushInput(InputSender *s)
{
    if (s->req.count == 0)
        return;
    if (!s->found)
        s->found = FindService(INPUT_SERVICE, TIMEOUT_POLL, &s->port) == ZUZU_OK;
    s->req.op = INPUT_PUSH;
    uint32_t len = (uint32_t)(offsetof(InputPushRequest, ev) + s->req.count * sizeof(InputEvent));
    if (s->found && CallService(s->port, &s->req, len, NULL, 0) == ERR_DEAD) {
        CloseHandle(&s->port);
        s->found = false;
    }
    s->req.count = 0;
}

void SendInput(InputSender *s, uint16_t type, uint16_t code, int32_t value)
{
    if (s->req.count == INPUT_PUSH_MAX)
        FlushInput(s);
    s->req.ev[s->req.count++] = (InputEvent){
        .type = type, .code = code, .value = value, .time_ms = (uint32_t)GetUptimeMs()};
}

uint32_t ReadInputRing(InputRing *ring, InputEvent *out, uint32_t max)
{
    uint32_t n = GetShmRingAvail(&ring->hdr) / (uint32_t)sizeof(InputEvent);
    if (n > max)
        n = max;
    if (n == 0)
        return 0;
    return PopShmRing(&ring->hdr, ring->data, out, n * (uint32_t)sizeof(InputEvent)) /
           (uint32_t)sizeof(InputEvent);
}

void InitInputWriter(InputWriter *w, InputRing *ring)
{
    InitShmRing(&ring->hdr, INPUT_RING_BYTES);
    *w = (InputWriter){.ring = ring};
}

bool WriteInput(InputWriter *w, const InputEvent *ev)
{
    if (!w->ring)
        return false;
    uint32_t used = w->head - __atomic_load_n(&w->ring->hdr.tail, __ATOMIC_ACQUIRE);
    if (used > INPUT_RING_BYTES - sizeof(*ev))
        return false;
    memcpy(&w->ring->data[w->head % INPUT_RING_BYTES], ev, sizeof(*ev));
    w->head += (uint32_t)sizeof(*ev);
    __atomic_store_n(&w->ring->hdr.head, w->head, __ATOMIC_RELEASE);
    return true;
}
