/**
 * @file
 * @brief Time service.
 */

#include <convert.h>
#include <msg/client.h>
#include <msg/server.h>
#include <net/nettypes.h>
#include <net/socket.h>
#include <proto/time.h>
#include <rnd/rnd.h>
#include <string.h>
#include <util/tz.h>
#include <ztask/zone.h>
#include <ztask/ztask.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "timesvc"
#include <util/log.h>

/** @brief UDP port of NTP servers. */
#define NTP_PORT 123
/** @brief How long one attempt waits for its reply, in milliseconds. */
#define NTP_TIMEOUT_MS 2000u
/** @brief First byte of a request: version 4, client mode. */
#define NTP_CLIENT 0x23
/** @brief Mode field of a server's reply. */
#define NTP_MODE_SERVER 4
/** @brief Leap field of a server that is not synchronised itself. */
#define NTP_LEAP_UNSYNCED 3
/** @brief Seconds from 1900, where NTP starts counting, to 1970. */
#define NTP_UNIX_SECS 2208988800LL

/** @brief An SNTP packet (RFC 4330); every field is big-endian. */
typedef struct {
    uint8_t li_vn_mode;  /**< Leap 2 bits, version 3 bits, mode 3 bits. */
    uint8_t stratum;     /**< Distance from a reference clock; 1 to 15 from a usable server. */
    uint8_t poll;        /**< Unused. */
    uint8_t precision;   /**< Unused. */
    uint32_t root_delay; /**< Unused. */
    uint32_t root_disp;  /**< Unused. */
    uint32_t ref_id;     /**< Unused. */
    uint32_t ref[2];     /**< Unused. */
    uint32_t orig[2];    /**< The request's tx, echoed back. */
    uint32_t rx[2];      /**< When the server got the request. */
    uint32_t tx[2];      /**< When the server answered; random in our requests. */
} NtpPacket;

_Static_assert(sizeof(NtpPacket) == 48, "NtpPacket size");

static Ipv4Addr g_server; /* network byte order */
static Shm g_shm;         /* holds the TimePage */
static TimePage *g_page;
static Zone g_write_zone; /* the sync task and the loop both write the page */

/** @brief Start changing the page; readers wait until EndWrite(). */
static void BeginWrite(void)
{
    EnterZone(&g_write_zone);
    __atomic_store_n(&g_page->seq, g_page->seq + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
}

/** @brief Publish the changes made since BeginWrite(). */
static void EndWrite(void)
{
    __atomic_store_n(&g_page->seq, g_page->seq + 1, __ATOMIC_RELEASE);
    ExitZone(&g_write_zone);
}

/** @brief Publish a new offset between Unix time and uptime. */
static void SetOffset(int64_t offset_us)
{
    volatile TimePage *p = g_page;
    BeginWrite();
    p->offset_us = offset_us;
    p->synced = 1;
    EndWrite();
}

/** @brief Unix time in microseconds from an NTP timestamp; small seconds are after 2036. */
static int64_t NtpToUnixUs(const uint32_t ts[2])
{
    int64_t secs = ntohl(ts[0]);
    if (secs < NTP_UNIX_SECS)
        secs += 1LL << 32;
    uint64_t frac = ntohl(ts[1]);
    return (secs - NTP_UNIX_SECS) * 1000000 + (int64_t)((frac * 1000000u) >> 32);
}

/**
 * @brief Ask g_server for the time once and publish the new offset.
 * @param[in] sock Bound UDP socket.
 * @param[in] rnd  Port of RND_SERVICE.
 * @return ZUZU_OK, ERR_TIMEOUT with no answer, ERR_MALFORMED if the server has no usable time, or
 *         another error code.
 */
static Err SyncOnce(int sock, Handle rnd)
{
    NtpPacket req = {.li_vn_mode = NTP_CLIENT};
    Err rc = GetRandom(rnd, req.tx, sizeof(req.tx));
    if (rc != ZUZU_OK)
        return rc;

    int64_t t1 = (int64_t)GetUptimeUs();
    rc = SendToSocket(sock, g_server, NTP_PORT, &req, sizeof(req));
    if (rc != ZUZU_OK)
        return rc;

    uint64_t deadline = GetUptimeMs() + NTP_TIMEOUT_MS;
    NtpPacket rep;
    int64_t t4;
    for (;;) {
        uint64_t now = GetUptimeMs();
        if (now >= deadline)
            return ERR_TIMEOUT;
        uint32_t ip = 0;
        uint16_t port = 0;
        uint32_t n;
        rc = RecvFromSocket(sock, &rep, sizeof(rep), &n, &ip, &port, (Duration)(deadline - now));
        t4 = (int64_t)GetUptimeUs();
        if (rc != ZUZU_OK)
            return rc;
        if (n == sizeof(rep) && ip == g_server && port == NTP_PORT &&
            memcmp(rep.orig, req.tx, sizeof(rep.orig)) == 0)
            break;
    }

    if ((rep.li_vn_mode & 7) != NTP_MODE_SERVER || (rep.li_vn_mode >> 6) == NTP_LEAP_UNSYNCED ||
        rep.stratum < 1 || rep.stratum > 15 || (!rep.tx[0] && !rep.tx[1]))
        return ERR_MALFORMED;

    int64_t t2 = NtpToUnixUs(rep.rx);
    int64_t t3 = NtpToUnixUs(rep.tx);
    int64_t delay = (t4 - t1) - (t3 - t2);
    if (delay < 0)
        delay = 0;
    SetOffset(t3 + delay / 2 - t4);
    return ZUZU_OK;
}

/** @brief Keep the time synced: hourly, or sooner while attempts fail. */
static void SyncMain(void *arg)
{
    (void)arg;
    Handle rnd, netd = HANDLE_NONE;
    Err rc = FindService(RND_SERVICE, TIMEOUT_INFINITE, &rnd);
    if (rc == ZUZU_OK)
        rc = FindService(NET_SERVICE, TIMEOUT_INFINITE, &netd);
    CloseHandle(&netd);
    int sock;
    if (rc == ZUZU_OK)
        rc = OpenSocket(SOCK_KIND_UDP, &sock);
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "Couldn't create socket: %s", StrToError(rc));
        return;
    }
    rc = BindSocket(sock, 0);
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "Couldn't bind socket: %s", StrToError(rc));
        CloseSocket(sock);
        return;
    }

    Duration retry = 2000;
    bool synced = false;
    for (;;) {
        if (SyncOnce(sock, rnd) == ZUZU_OK) {
            if (!synced)
                LOG_INFO(LOG_TAG, "Synchronized time");
            retry = 2000;
            synced = true;
            Sleep(3600 * 1000); // 1 hour
        } else {
            Sleep(retry);
            retry = retry * 2 > 60000 ? 60000 : retry * 2;
        }
    }
}

/** @brief Reply with a read-only handle to the page. */
static Err OnGetPage(Request *r, const void *msg)
{
    (void)msg;
    return ReplyWithHandle(r, NULL, 0, g_shm.mem, PERM_MAP);
}

/** @brief Publish a new system time zone. */
static Err OnSetZone(Request *r, const void *msg)
{
    (void)r;
    const TimeZone *zone = &((const TimeSetZoneRequest *)msg)->zone;
    TzRule rule;
    if (!zone->name[0] || !memchr(zone->name, '\0', sizeof(zone->name)) ||
        !memchr(zone->rule, '\0', sizeof(zone->rule)) || !ParseTzRule(zone->rule, &rule))
        return ERR_BADARG;

    BeginWrite();
    memcpy(&g_page->zone, zone, sizeof(*zone));
    EndWrite();
    return ZUZU_OK;
}

static const Op kOps[] = {
    {TIME_GET_PAGE, sizeof(ProtoRequest), 0, OnGetPage},
    {TIME_SET_ZONE, sizeof(TimeSetZoneRequest), 0, OnSetZone},
};

/** @brief Create the page, then serve it and start syncing. */
static Err Start(Server *server, Loop *loop)
{
    TRY(CreateSharedMemory(&g_shm, sizeof(TimePage)));
    g_page = g_shm.ptr;
    g_page->zone = (TimeZone){.name = "UTC", .rule = "UTC0"};
    TRY(InitZone(&g_write_zone));
    TRY(InitLoop(loop));
    TRY(StartServer(server, loop,
                    &(ServerSpec){.name = TIME_SERVICE, .ops = kOps, .op_count = OP_COUNT(kOps)}));
    return SpawnDetachedZTask(SyncMain, NULL, 0);
}

int main(int argc, char **argv)
{
    const char *address = argc > 1 ? argv[1] : "162.159.200.1";
    if (!ParseIpv4(address, &g_server)) {
        LOG_ERROR(LOG_TAG, "bad server address %s", address);
        return ERR_BADARG;
    }

    Loop loop;
    Server server;
    Err rc = Start(&server, &loop);
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "cannot start: %s", StrToError(rc));
        return rc;
    }
    return RunLoop(&loop);
}
