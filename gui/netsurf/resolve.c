/**
 * @file
 * @brief A non-blocking DNS client for NetSurf: A-record queries over UDP to netd's DNS server.
 */

#include <stdbool.h>
#include <string.h>
#include <strings.h>

#include <net/nettypes.h>
#include <net/protocols/netd.h>
#include <net/socket.h>
#include <zuzu/msg.h>
#include <zuzu/service.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

#include "zuzu_netsurf.h"

#define DNS_PORT 53U
#define CACHE_N 32U
#define NAME_MAX_LEN 128U
#define RETRY_MS 1000U
#define TRIES 4U
#define FAILED_TTL_MS 10000U
#define PACKET_MAX 512U
#define TYPE_A 1U
#define CLASS_IN 1U

typedef enum {
    ENTRY_FREE,
    ENTRY_PENDING,
    ENTRY_DONE,
    ENTRY_FAILED,
} EntryState;

typedef struct {
    EntryState state;
    char name[NAME_MAX_LEN];
    uint32_t ip;
    uint16_t id;
    uint32_t tries;
    uint64_t sent_at;
    uint64_t used_at;
} Entry;

static Entry g_cache[CACHE_N];
static int g_sock = -1;
static uint32_t g_server;
static uint16_t g_next_id = 1;

static bool Server(void)
{
    if (g_server)
        return true;
    Handle netd = LookupService("/svc/netd");
    if (netd < 0)
        return false;
    uint8_t op = NETD_GET_NETIF;
    uint32_t got = 0;
    MsgWrite(&op, sizeof(op));
    Err rc = CallPort(netd, sizeof(op), -1, &got, NULL);
    NetdNetif nif;
    if (rc != ZUZU_OK || got < sizeof(nif))
        return false;
    MsgRead(&nif, sizeof(nif));
    g_server = nif.dns ? nif.dns : nif.gateway;
    return g_server != 0;
}

static bool Send(Entry *e)
{
    if (g_sock < 0) {
        g_sock = SockOpen(SOCK_KIND_UDP);
        if (g_sock < 0)
            return false;
        if (SockBind(g_sock, 0) != ZUZU_OK) {
            SockClose(g_sock);
            g_sock = -1;
            return false;
        }
    }
    if (!Server())
        return false;

    uint8_t pkt[PACKET_MAX];
    uint32_t n = 0;
    pkt[n++] = (uint8_t)(e->id >> 8);
    pkt[n++] = (uint8_t)e->id;
    pkt[n++] = 0x01;
    pkt[n++] = 0x00;
    pkt[n++] = 0;
    pkt[n++] = 1;
    memset(&pkt[n], 0, 6);
    n += 6;
    const char *label = e->name;
    while (*label) {
        const char *dot = strchr(label, '.');
        size_t len = dot ? (size_t)(dot - label) : strlen(label);
        if (len == 0 || len > 63 || n + len + 6 > sizeof(pkt))
            return false;
        pkt[n++] = (uint8_t)len;
        memcpy(&pkt[n], label, len);
        n += (uint32_t)len;
        label += len + (dot ? 1 : 0);
    }
    pkt[n++] = 0;
    pkt[n++] = 0;
    pkt[n++] = TYPE_A;
    pkt[n++] = 0;
    pkt[n++] = CLASS_IN;

    e->tries++;
    e->sent_at = UptimeMs();
    return SockSendTo(g_sock, g_server, DNS_PORT, pkt, (uint16_t)n) == ZUZU_OK;
}

static uint32_t SkipName(const uint8_t *p, uint32_t len, uint32_t off)
{
    while (off < len) {
        uint8_t c = p[off];
        if (c == 0)
            return off + 1;
        if ((c & 0xC0) == 0xC0)
            return off + 2;
        off += 1U + c;
    }
    return len + 1;
}

static void Answer(const uint8_t *p, uint32_t len)
{
    if (len < 12)
        return;
    uint16_t id = (uint16_t)((p[0] << 8) | p[1]);
    Entry *e = NULL;
    for (uint32_t i = 0; i < CACHE_N; i++) {
        if (g_cache[i].state == ENTRY_PENDING && g_cache[i].id == id)
            e = &g_cache[i];
    }
    if (!e)
        return;
    uint32_t rcode = p[3] & 0x0FU;
    uint32_t qd = (uint32_t)((p[4] << 8) | p[5]);
    uint32_t an = (uint32_t)((p[6] << 8) | p[7]);
    if (rcode != 0 || an == 0) {
        e->state = ENTRY_FAILED;
        return;
    }
    uint32_t off = 12;
    for (uint32_t i = 0; i < qd; i++)
        off = SkipName(p, len, off) + 4;
    for (uint32_t i = 0; i < an && off < len; i++) {
        off = SkipName(p, len, off);
        if (off + 10 > len)
            break;
        uint32_t type = (uint32_t)((p[off] << 8) | p[off + 1]);
        uint32_t rdlen = (uint32_t)((p[off + 8] << 8) | p[off + 9]);
        off += 10;
        if (off + rdlen > len)
            break;
        if (type == TYPE_A && rdlen == 4) {
            e->ip = (uint32_t)p[off] | ((uint32_t)p[off + 1] << 8) |
                    ((uint32_t)p[off + 2] << 16) | ((uint32_t)p[off + 3] << 24);
            e->state = ENTRY_DONE;
            return;
        }
        off += rdlen;
    }
    e->state = ENTRY_FAILED;
}

void ResolverPoll(void)
{
    if (g_sock >= 0) {
        uint8_t pkt[PACKET_MAX];
        int n;
        while ((n = SockRecvFrom(g_sock, pkt, sizeof(pkt), NULL, NULL, TIMEOUT_POLL)) > 0)
            Answer(pkt, (uint32_t)n);
    }
    uint64_t now = UptimeMs();
    for (uint32_t i = 0; i < CACHE_N; i++) {
        Entry *e = &g_cache[i];
        if (e->state != ENTRY_PENDING || now - e->sent_at < RETRY_MS)
            continue;
        if (e->tries >= TRIES || !Send(e))
            e->state = ENTRY_FAILED;
    }
}

static Entry *Slot(void)
{
    Entry *victim = &g_cache[0];
    for (uint32_t i = 0; i < CACHE_N; i++) {
        if (g_cache[i].state == ENTRY_FREE)
            return &g_cache[i];
        if (g_cache[i].state != ENTRY_PENDING && g_cache[i].used_at < victim->used_at)
            victim = &g_cache[i];
    }
    return victim->state == ENTRY_PENDING ? NULL : victim;
}

static ResolveStatus Query(Entry *e, const char *host)
{
    memset(e, 0, sizeof(*e));
    strcpy(e->name, host);
    e->state = ENTRY_PENDING;
    e->id = g_next_id++;
    e->used_at = UptimeMs();
    if (!Send(e)) {
        e->state = ENTRY_FAILED;
        return RESOLVE_FAILED;
    }
    return RESOLVE_PENDING;
}

ResolveStatus ResolverLookup(const char *host, uint32_t *ip)
{
    if (Ipv4ToBytes(host, ip))
        return RESOLVE_DONE;
    if (strlen(host) >= NAME_MAX_LEN)
        return RESOLVE_FAILED;

    for (uint32_t i = 0; i < CACHE_N; i++) {
        Entry *e = &g_cache[i];
        if (e->state == ENTRY_FREE || strcasecmp(e->name, host) != 0)
            continue;
        e->used_at = UptimeMs();
        if (e->state == ENTRY_DONE) {
            *ip = e->ip;
            return RESOLVE_DONE;
        }
        if (e->state == ENTRY_PENDING)
            return RESOLVE_PENDING;
        if (e->used_at - e->sent_at < FAILED_TTL_MS)
            return RESOLVE_FAILED;
        return Query(e, host);
    }

    Entry *e = Slot();
    return e ? Query(e, host) : RESOLVE_PENDING;
}
