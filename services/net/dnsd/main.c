/**
 * @file
 * @brief DNS server for one LAN interface: dnsd [interface].
 */

#include <msg/client.h>
#include <net/config.h>
#include <net/nettypes.h>
#include <net/socket.h>
#include <rnd/rnd.h>
#include <string.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "dnsd"
#include <convert.h>
#include <util/log.h>

/** @brief Interface served when none is named. */
#define DEFAULT_INTERFACE "pwire0"
/** @brief How often to look for the interface while it isn't ready, in milliseconds. */
#define LAN_POLL_MS 500
#define PACKET_MAX 4096
#define DNS_PORT 53
#define PENDING_MAX 64
#define TICK_MS 250
#define RETRY_MS 2000
#define TRIES_MAX 3

typedef struct {
    bool used;
    Ipv4Addr client; /* who to answer */
    uint16_t client_port;
    uint16_t client_id; /* their ID, to put back */
    uint16_t id;        /* our random ID */
    uint64_t sent_ms;
    uint8_t tries;
    uint16_t len;
    uint8_t query[512]; /* kept for resending */
} Pending;

static Handle g_netd;
static Handle g_rnd;
static NetIf g_lan;
static int g_client_sock;   /* port 53 */
static int g_upstream_sock; /* random port */
static Pending g_pending[PENDING_MAX];

/** @brief Offset just past the packet's only question, or 0 if it is malformed. */
static size_t SkipQuestion(const uint8_t *pkt, size_t pktsz)
{
    if (pktsz < 12 || pkt[4] != 0 || pkt[5] != 1)
        return 0;

    size_t off = 12;
    while (off < pktsz && pkt[off] != 0) {
        if (pkt[off] > 63)
            return 0;
        off += 1 + pkt[off];
    }
    return off + 5 <= pktsz ? off + 5 : 0;
}

/** @brief Wait until interface @p name exists and has an address. */
static Err WaitForLan(Handle netd, const char *name, NetIf *out)
{
    for (;;) {
        Err rc = FindNetInterface(netd, name, out);
        if (rc == ZUZU_OK && out->ip)
            return ZUZU_OK;
        if (rc != ZUZU_OK && rc != ERR_NOENT)
            return rc;
        Sleep(LAN_POLL_MS);
    }
}

/** @brief The first DNS server netd has on any interface, or 0. */
static Ipv4Addr FindDns(Handle netd)
{
    NetIf nif;
    for (uint32_t i = 0; GetNetInterface(netd, i, &nif) == ZUZU_OK; i = nif.index + 1) {
        if (nif.dns)
            return nif.dns;
    }
    return 0;
}

/** @brief Send a stored query to the upstream server. */
static void SendQuery(Pending *p)
{
    p->sent_ms = GetUptimeMs();
    p->tries++;
    Ipv4Addr dns = FindDns(g_netd);
    if (dns)
        SendToSocket(g_upstream_sock, dns, DNS_PORT, p->query, p->len);
}

static void HandleQuery(const uint8_t *pkt, uint32_t len, Ipv4Addr ip, uint16_t port)
{
    bool local = (ip & 0xff) == 127;
    bool on_lan = (ip & g_lan.netmask) == (g_lan.ip & g_lan.netmask);
    if (!local && !on_lan)
        return;

    if (len > sizeof(g_pending[0].query))
        return;
    if (SkipQuestion(pkt, len) == 0)
        return;
    if (pkt[2] & 0x80)
        return;

    for (int i = 0; i < PENDING_MAX; i++) {
        Pending *p = &g_pending[i];
        if (p->used)
            continue;
        uint16_t id;
        if (GetRandom(g_rnd, &id, sizeof(id)) != ZUZU_OK)
            return;
        p->used = true;
        p->client = ip;
        p->client_port = port;
        memcpy(&p->client_id, pkt, 2);
        p->id = id;
        p->tries = 0;
        p->len = (uint16_t)len;
        memcpy(p->query, pkt, len);
        memcpy(p->query, &p->id, 2);
        SendQuery(p);
        return;
    }
}

static void HandleReply(uint8_t *pkt, uint32_t len, Ipv4Addr ip, uint16_t port) {
    if (ip != FindDns(g_netd) || port != DNS_PORT) return;
    size_t end = SkipQuestion(pkt, len);
    if (end == 0 || !(pkt[2] & 0x80)) return;
    uint16_t incoming_id;
    memcpy(&incoming_id, pkt, sizeof(incoming_id));
    for (int i = 0; i < PENDING_MAX; i++) {
        Pending *p = &g_pending[i];
        if (!p->used || incoming_id != p->id)
            continue;
        if (SkipQuestion(p->query, p->len) != end || memcmp(pkt + 12, p->query + 12, end - 12) != 0)
            return;
        memcpy(pkt, &p->client_id, sizeof(p->client_id));
        SendToSocket(g_client_sock, p->client, p->client_port, pkt, (uint16_t)len);
        p->used = false;
        return;
    }
}

/** @brief Tell the client that its query failed (SERVFAIL). */
static void SendFailure(Pending *p)
{
    size_t end = SkipQuestion(p->query, p->len);
    memcpy(p->query, &p->client_id, 2);
    p->query[2] |= 0x80;          /* a reply */
    p->query[3] = 0x82;           /* recursion available, SERVFAIL */
    memset(p->query + 6, 0, 6);   /* no records */
    SendToSocket(g_client_sock, p->client, p->client_port, p->query, (uint16_t)end);
}

/** @brief Resend or give up on old queries; true while any is still waiting. */
static bool CheckTimeouts(void)
{
    bool waiting = false;
    for (int i = 0; i < PENDING_MAX; i++) {
        Pending *p = &g_pending[i];
        if (!p->used)
            continue;
        if (GetUptimeMs() - p->sent_ms < RETRY_MS) {
            waiting = true;
            continue;
        }
        if (p->tries < TRIES_MAX) {
            SendQuery(p);
            waiting = true;
            continue;
        }
        SendFailure(p);
        p->used = false;
    }
    return waiting;
}

/** @brief Serve interface @p name; returns only on an error. */
static Err Serve(const char *name)
{
    static uint8_t packet[PACKET_MAX];

    TRY(FindService(NET_SERVICE, TIMEOUT_INFINITE, &g_netd));
    TRY(FindService(RND_SERVICE, TIMEOUT_INFINITE, &g_rnd));
    TRY(WaitForLan(g_netd, name, &g_lan));

    TRY(OpenSocket(SOCK_KIND_UDP, &g_client_sock));
    TRY(BindSocket(g_client_sock, DNS_PORT));
    TRY(OpenSocket(SOCK_KIND_UDP, &g_upstream_sock));
    TRY(BindSocket(g_upstream_sock, 0));
    LOG_INFO(LOG_TAG, "serving %s at %u.%u.%u.%u", name, IP4(g_lan.ip));

    for (;;) {
        uint32_t len, ip;
        uint16_t port;
        while (RecvFromSocket(g_client_sock, packet, sizeof(packet), &len, &ip, &port,
                              TIMEOUT_POLL) == ZUZU_OK)
            HandleQuery(packet, len, ip, port);
        while (RecvFromSocket(g_upstream_sock, packet, sizeof(packet), &len, &ip, &port,
                              TIMEOUT_POLL) == ZUZU_OK)
            HandleReply(packet, len, ip, port);

        bool waiting = CheckTimeouts();
        Err rc = WaitSocket(waiting ? TICK_MS : TIMEOUT_INFINITE);
        if (rc != ZUZU_OK && rc != ERR_TIMEOUT)
            return rc;
    }
}

int main(int argc, char **argv)
{
    const char *name = argc > 1 ? argv[1] : DEFAULT_INTERFACE;
    Err rc = Serve(name);
    LOG_ERROR(LOG_TAG, "stopped serving %s: %s", name, StrToError(rc));
    return rc;
}
