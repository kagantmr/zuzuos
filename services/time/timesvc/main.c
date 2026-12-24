/**
 * @file
 * @brief Time service.
 */

#include <convert.h>
#include <dev/protocols/rnd.h>
#include <ztask/ztask.h>
#include <dev/protocols/time.h>
#include <net/nettypes.h>
#include <net/socket.h>
#include <zuzu/service.h>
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
static Handle g_time_page = -1;
static Handle g_port = -1;
static TimePage *g_page;

/** @brief Create and map the page clients read. */
static Err InitPage(void)
{
    g_time_page = CreateMem(1, 0);
    if (g_time_page < 0)
        return g_time_page;
    void *va = MemMap(g_time_page, 0, PROT_RW);
    if (PtrIsErr(va))
        return (Err)(VirtAddr)va;
    memset(va, 0, sizeof(TimePage));
    g_page = (TimePage *)va;
    return ZUZU_OK;
}

/** @brief Reply with just a status word. */
static void ReplyStatus(Err status)
{
    memcpy(GetMessageBox(), &status, sizeof(status));
    Reply(sizeof(status), -1);
}
/** @brief Publish a new offset between Unix time and uptime. */
static void SetOffset(int64_t offset_us)
{
    volatile TimePage *p = g_page;
    uint32_t seq = p->seq;
    __atomic_store_n(&g_page->seq, seq + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    p->offset_us = offset_us;
    p->synced = 1;
    __atomic_store_n(&g_page->seq, seq + 2, __ATOMIC_RELEASE);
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
    Err rc = RndGet(rnd, (uint8_t *)req.tx, sizeof(req.tx));
    if (rc != ZUZU_OK)
        return rc;

    int64_t t1 = (int64_t)UptimeUs();
    rc = SockSendTo(sock, g_server, NTP_PORT, &req, sizeof(req));
    if (rc != ZUZU_OK)
        return rc;

    uint64_t deadline = UptimeMs() + NTP_TIMEOUT_MS;
    NtpPacket rep;
    int64_t t4;
    for (;;) {
        uint64_t now = UptimeMs();
        if (now >= deadline)
            return ERR_TIMEOUT;
        uint32_t ip = 0;
        uint16_t port = 0;
        int n = SockRecvFrom(sock, &rep, sizeof(rep), &ip, &port, (Duration)(deadline - now));
        t4 = (int64_t)UptimeUs();
        if (n < 0)
            return (Err)n;
        if (n == (int)sizeof(rep) && ip == g_server && port == NTP_PORT &&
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
    Handle rnd = WaitForService(RND_SERVICE);
    HandleClose(WaitForService("/svc/netd"));

    int sock = SockOpen(SOCK_KIND_UDP);
    if (sock < 0) {
        LOG_ERROR(LOG_TAG, "Couldn't create socket: %s", StrToError(sock));
        return;
    }
    Err rc = SockBind(sock, 0);
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "Couldn't bind socket: %s", StrToError(rc));
        SockClose(sock);
        return;
    }

    Duration retry = 2000;
    bool synced = false;
    for (;;) {
        if (SyncOnce(sock, rnd) == ZUZU_OK) {
            if (!synced) LOG_INFO(LOG_TAG, "Synchronized time");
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
static void HandleGetPage(void)
{
    Handle ro = -1;
    Err rc = HandleDup(g_time_page, PERM_MAP | PERM_TXFR, MARKER_NONE, &ro);
    if (rc != ZUZU_OK) {
        ReplyStatus(rc);
        return;
    }
    memcpy(GetMessageBox(), &rc, sizeof(rc));
    Reply(sizeof(rc), ro);
    HandleClose(ro);
}

int main(int argc, char **argv)
{
    const char *server = argc > 1 ? argv[1] : "162.159.200.1";
    if (!Ipv4ToBytes(server, &g_server)) {
        LOG_ERROR(LOG_TAG, "bad server address %s", server);
        return ERR_BADARG;
    }
    
    Err rc;

    rc = InitPage();
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "Couldn't init time page: %s", StrToError(rc));
        return rc;
    }

    g_port = CreatePort();

    if (g_port < 0) {
        LOG_ERROR(LOG_TAG, "Couldn't create port");
        return g_port;
    }

    rc = RegisterService(TIME_SERVICE, g_port);
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "Couldn't register with name server: %s", StrToError(rc));
        return rc;
    }

    rc = ZTaskSpawnDetached(SyncMain, NULL, 0);
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "Couldn't start the sync task: %s", StrToError(rc));
        return rc;
    }

    for (;;) {
        Duration timeout = TIMEOUT_INFINITE;
        PortWaitResult r = WaitOnPort(g_port, timeout);

        if (r.status == ZUZU_OK) {
            if (r.granted >= 0)
                HandleClose(r.granted);

            uint32_t cmd = 0;
            if (r.xlen >= sizeof(cmd))
                memcpy(&cmd, GetMessageBox(), sizeof(cmd));
            if (cmd == TIME_GET_PAGE)
                HandleGetPage();
            else
                ReplyStatus(ERR_NOSYS);
        }
    }

    return ZUZU_OK;
}
