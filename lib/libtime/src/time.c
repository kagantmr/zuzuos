/**
 * @file
 * @brief Client side of timesvc.
 */

#include <msg/client.h>
#include <time/time.h>
#include <zuzu/shm.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

const TimePage *MapTimePage(void)
{
    Handle port;
    if (FindService(TIME_SERVICE, TIMEOUT_POLL, &port) != ZUZU_OK)
        return NULL;
    ProtoRequest req = {.op = TIME_GET_PAGE};
    Handle page;
    CallSpec call = {.req = &req, .req_len = sizeof(req), .take = &page};
    Err rc = CallServiceEx(port, &call);
    CloseHandle(&port);
    if (rc != ZUZU_OK)
        return NULL;
    Shm shm;
    if (MapSharedMemory(&shm, page, PROT_READ) != ZUZU_OK) {
        CloseHandle(&page);
        return NULL;
    }
    return shm.ptr;
}

/**
 * @brief Waits until timesvc is not writing the page.
 *
 * Sleeps rather than spins, so a reader that outranks timesvc lets it finish.
 *
 * @param[in] p The page.
 * @return The page's sequence number, which is even.
 */
static uint32_t WaitStableSeq(const TimePage *p)
{
    uint32_t seq;
    while ((seq = __atomic_load_n(&p->seq, __ATOMIC_ACQUIRE)) & 1u)
        Sleep(1);
    return seq;
}

bool ReadTimePage(const TimePage *p, int64_t *out)
{
    uint32_t seq, synced;
    int64_t off;
    do {
        seq = WaitStableSeq(p);
        synced = ((const volatile TimePage *)p)->synced;
        off = ((const volatile TimePage *)p)->offset_us;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
    } while (seq != __atomic_load_n(&p->seq, __ATOMIC_RELAXED));
    if (!synced)
        return false;
    *out = (int64_t)GetUptimeUs() + off;
    return true;
}

void ReadTimeZonePage(const TimePage *p, TimeZone *out)
{
    uint32_t seq;
    do {
        seq = WaitStableSeq(p);
        for (size_t i = 0; i < sizeof(*out); i++)
            ((char *)out)[i] = ((const volatile char *)&p->zone)[i];
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
    } while (seq != __atomic_load_n(&p->seq, __ATOMIC_RELAXED));
}

const TimePage *FindTimePage(void)
{
    static const TimePage *page;
    static uint64_t next_try_ms;
    if (!page) {
        uint64_t now = GetUptimeMs();
        if (now < next_try_ms)
            return NULL;
        next_try_ms = now + TIME_RETRY_MS;
        page = MapTimePage();
    }
    return page;
}

bool ReadTime(int64_t *out)
{
    const TimePage *page = FindTimePage();
    return page && ReadTimePage(page, out);
}

bool ReadTimeZone(TimeZone *out)
{
    const TimePage *page = FindTimePage();
    if (!page)
        return false;
    ReadTimeZonePage(page, out);
    return true;
}

Err SetTimeZone(const TimeZone *zone)
{
    Handle port;
    Err rc = FindService(TIME_SERVICE, TIMEOUT_POLL, &port);
    if (rc != ZUZU_OK)
        return rc;
    TimeSetZoneRequest req = {.op = TIME_SET_ZONE, .zone = *zone};
    rc = CallService(port, &req, sizeof(req), NULL, 0);
    CloseHandle(&port);
    return rc;
}
