/**
 * @file
 * @brief Client side of timesvc.
 */

#include <msg/client.h>
#include <time/time.h>
#include <zuzu/shm.h>
#include <zuzu/uptime.h>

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

bool ReadTimePage(const TimePage *p, int64_t *out)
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
    *out = (int64_t)GetUptimeUs() + off;
    return true;
}

bool ReadTime(int64_t *out)
{
    static const TimePage *page;
    static uint64_t next_try_ms;
    if (!page) {
        uint64_t now = GetUptimeMs();
        if (now < next_try_ms)
            return false;
        next_try_ms = now + TIME_RETRY_MS;
        page = MapTimePage();
    }
    return page && ReadTimePage(page, out);
}
