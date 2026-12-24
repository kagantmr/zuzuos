/**
 * @file
 * @brief Client side of timesvc.
 */

#include <msg/client.h>
#include <time/time.h>
#include <zuzu/shm.h>
#include <zuzu/uptime.h>

const TimePage *TimeMapPage(void)
{
    Handle port;
    if (ServiceFind(TIME_SERVICE, TIMEOUT_POLL, &port) != ZUZU_OK)
        return NULL;
    ProtoRequest req = {.op = TIME_GET_PAGE};
    Handle page;
    CallSpec call = {.req = &req, .req_len = sizeof(req), .take = &page};
    Err rc = CallWith(port, &call);
    HandleDrop(&port);
    if (rc != ZUZU_OK)
        return NULL;
    Shm shm;
    if (ShmMap(&shm, page, PROT_READ) != ZUZU_OK) {
        HandleDrop(&page);
        return NULL;
    }
    return shm.ptr;
}

bool TimeNowUs(const TimePage *p, int64_t *out)
{
    uint32_t seq, synced;
    int64_t off;
    do {
        seq = __atomic_load_n(&p->seq, __ATOMIC_ACQUIRE);
        synced = ((const volatile TimePage *)p)->synced;
        off = ((const volatile TimePage *)p)->offset_us;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
    } while ((seq & 1u) || seq != __atomic_load_n(&p->seq, __ATOMIC_RELAXED));
    if (!synced)
        return false;
    *out = (int64_t)UptimeUs() + off;
    return true;
}

bool TimeRead(int64_t *out)
{
    static const TimePage *page;
    static uint64_t next_try_ms;
    if (!page) {
        uint64_t now = UptimeMs();
        if (now < next_try_ms)
            return false;
        next_try_ms = now + TIME_RETRY_MS;
        page = TimeMapPage();
    }
    return page && TimeNowUs(page, out);
}
