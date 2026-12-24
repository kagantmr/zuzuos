/**
 * @file
 * @brief Event loop.
 */

#include <loop/loop.h>
#include <stddef.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

/** @brief Mask for one event bit. */
#define MASK(bit) (1u << (bit))

Err InitLoop(Loop *loop)
{
    *loop = (Loop){.event = HANDLE_NONE};
    return CreateEvent(&loop->event);
}

/**
 * @brief Takes a free bit for a callback.
 *
 * @param[in]  loop  Loop.
 * @param[in]  avoid Bits not to take.
 * @param[in]  fn    Function to call.
 * @param[in]  ctx   Its argument.
 * @param[out] bit   Receives the bit.
 * @return ZUZU_OK, or ERR_BUSY if no bit is free.
 */
static Err TakeBit(Loop *loop, uint32_t avoid, LoopFn fn, void *ctx, uint32_t *bit)
{
    for (uint32_t b = 0; b < LOOP_MAX_SOURCES; b++) {
        if ((loop->used | avoid) & MASK(b))
            continue;
        loop->used |= MASK(b);
        loop->sources[b] = (LoopSource){.fn = fn, .ctx = ctx};
        *bit = b;
        return ZUZU_OK;
    }
    return ERR_BUSY;
}

Err ReserveLoopBit(Loop *loop, LoopFn fn, void *ctx, uint32_t *bit)
{
    TRY(TakeBit(loop, 0, fn, ctx, bit));
    loop->bound |= MASK(*bit);
    return ZUZU_OK;
}

Err AddLoopSource(Loop *loop, EventType type, Handle obj, LoopFn fn, void *ctx, uint32_t *bit)
{
    uint32_t b;
    TRY(ReserveLoopBit(loop, fn, ctx, &b));
    Err rc = Bind(type, loop->event, obj, b);
    if (rc != ZUZU_OK) {
        RemoveLoopSource(loop, b);
        return rc;
    }
    if (bit)
        *bit = b;
    return ZUZU_OK;
}

Err AddLoopBell(Loop *loop, LoopFn fn, void *ctx, uint32_t *bit)
{
    return TakeBit(loop, loop->bound, fn, ctx, bit);
}

void RemoveLoopSource(Loop *loop, uint32_t bit)
{
    if (bit >= LOOP_MAX_SOURCES)
        return;
    loop->sources[bit] = (LoopSource){0};
    loop->used &= ~MASK(bit);
}

void SetLoopPassHandler(Loop *loop, LoopFn fn, void *ctx)
{
    loop->after = (LoopSource){.fn = fn, .ctx = ctx};
}

void CancelLoopTimer(Loop *loop, LoopTimer *timer)
{
    if (!timer->armed)
        return;
    LoopTimer **at = &loop->timers;
    while (*at && *at != timer)
        at = &(*at)->next;
    if (*at)
        *at = timer->next;
    timer->next = NULL;
    timer->armed = false;
}

void SetLoopTimer(Loop *loop, LoopTimer *timer, Duration after, LoopFn fn, void *ctx)
{
    CancelLoopTimer(loop, timer);
    timer->due_ms = GetUptimeMs() + after;
    timer->fn = fn;
    timer->ctx = ctx;
    timer->armed = true;
    LoopTimer **at = &loop->timers;
    while (*at && (*at)->due_ms <= timer->due_ms)
        at = &(*at)->next;
    timer->next = *at;
    *at = timer;
}

/**
 * @brief Fires every timer that is due and was armed before this call.
 *
 * @param[in] loop Loop.
 * @return true if one fired.
 */
static bool RunTimers(Loop *loop)
{
    uint64_t now = GetUptimeMs();
    uint32_t due = 0;
    for (const LoopTimer *t = loop->timers; t && t->due_ms <= now; t = t->next)
        due++;
    bool fired = false;
    for (; due > 0 && loop->timers && loop->timers->due_ms <= now; due--) {
        LoopTimer *t = loop->timers;
        CancelLoopTimer(loop, t);
        t->fn(t->ctx);
        fired = true;
    }
    return fired;
}

Err StepLoop(Loop *loop, Duration timeout)
{
    if (loop->timers) {
        uint64_t now = GetUptimeMs();
        uint64_t due = loop->timers->due_ms;
        uint64_t left = due > now ? due - now : 0;
        if (left < timeout)
            timeout = (Duration)left;
    }

    EventWaitResult ev = WaitOnEvent(loop->event, timeout, 0, false);
    if (ev.status != ZUZU_OK && ev.status != ERR_TIMEOUT)
        return ev.status;
    if (ev.status == ZUZU_OK) {
        for (uint32_t b = 0; b < LOOP_MAX_SOURCES; b++) {
            LoopSource s = loop->sources[b];
            if ((ev.bits & MASK(b)) && s.fn)
                s.fn(s.ctx);
        }
    }
    bool fired = RunTimers(loop);
    if (loop->after.fn)
        loop->after.fn(loop->after.ctx);
    return fired ? ZUZU_OK : ev.status;
}

Err RunLoop(Loop *loop)
{
    while (!loop->stopped) {
        Err rc = StepLoop(loop, TIMEOUT_INFINITE);
        if (rc != ZUZU_OK && rc != ERR_TIMEOUT)
            return rc;
    }
    loop->stopped = false;
    return loop->result;
}

void StopLoop(Loop *loop, Err result)
{
    loop->stopped = true;
    loop->result = result;
}
