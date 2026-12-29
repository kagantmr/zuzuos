/**
 * @file zone.c
 * @brief Implementation for zone synchronization utilities.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <ztask/zone.h>
#include <zuzu/types.h>
#include <zuzu/tls.h>
#include <zuzu/zuzu.h>

Err InitZone(Zone *z)
{
    z->locked = 0;
    z->owner = 0;
    z->event = SysCreateEvent();
    if (z->event < 0) {
        return z->event;
    }
    return ZUZU_OK;
}

Err DestroyZone(Zone *z)
{
    if (z->event >= 0 && DestroyHandle(z->event) != ZUZU_OK)
        return ERR_BUSY;
    z->event = HANDLE_NONE;
    z->locked = 0;
    z->owner = 0;
    return ZUZU_OK;
}

/**
 * @brief Finds the event waiters block on, creating it if there is none yet.
 *
 * @param[in] z The zone.
 * @return The event, or a negative error code if it could not be created.
 */
static Handle ZoneEvent(Zone *z)
{
    Handle ev = __atomic_load_n(&z->event, __ATOMIC_ACQUIRE);
    if (ev >= 0)
        return ev;
    Handle fresh = SysCreateEvent();
    if (fresh < 0)
        return fresh;
    Handle none = HANDLE_NONE;
    if (__atomic_compare_exchange_n(&z->event, &none, fresh, false, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE))
        return fresh;
    SysCloseHandle(fresh);
    return none;
}

Err EnterZone(Zone *z)
{
    int c = 0;
    if (atomic_compare_exchange_strong(&z->locked, &c, 1))
        goto acquired;                          /* fast path, no syscall */

    Handle ev;
    while ((ev = ZoneEvent(z)) < 0) {           /* no event to block on: poll */
        Sleep(1);
        c = 0;
        if (atomic_compare_exchange_strong(&z->locked, &c, 1))
            goto acquired;
    }
    while (atomic_exchange(&z->locked, 2) != 0) /* announce a waiter, or take it */
        WaitOn(ev, TIMEOUT_INFINITE);
acquired:
    z->owner = GetTls()->tid;
    return ZUZU_OK;
}

void ExitZone(Zone *z)
{
    z->owner = 0;
    if (atomic_exchange(&z->locked, 0) == 2)    /* only signal if someone may wait */
        Signal(z->event, 1, false);
}

Err TryEnterZone(Zone *z)
{
    int c = 0;
    if (!atomic_compare_exchange_strong(&z->locked, &c, 1))
        return ERR_BUSY;    /* held (1 or 2): never block, never touch the waiters state */
    z->owner = GetTls()->tid;
    return ZUZU_OK;
}
