#include "ipv4/nat.h"
#include "base/globals.h"
#include "base/netrand.h"
#include "base/timer.h"
#include "tcp/tcp.h"
#include "ipv4/icmp.h"
#include "ipv4/ip.h"
#include <convert.h>
#include <stddef.h>
#include <string.h>

#define NAT_LAN_HEADS 256
#define NAT_EXT_HEADS 256
#define NAT_SESS_HEADS 512
#define NAT_TIMEOUT_MS 120000u
#define NAT_SWEEP_MS 5000u

static NatMapping g_maps[NAT_MAPPINGS];
static NatSession g_sess[NAT_SESSIONS];

static uint16_t g_by_lan[NAT_LAN_HEADS];
static uint16_t g_by_ext[NAT_EXT_HEADS];
static uint16_t g_by_sess[NAT_SESS_HEADS];
static uint32_t g_seed;

static uint32_t g_drop_full;
static uint32_t g_drop_noport;
static uint32_t g_out;
static uint32_t g_in;
static uint32_t g_filtered;
static Timer g_sweep;

/** @brief Rotates @p word left by @p shift bits. */
static inline uint32_t Rol32(uint32_t word, unsigned int shift)
{
    return (word << (shift & 31)) | (word >> ((-shift) & 31));
}

/** @brief Jenkins lookup3 hash of three words. */
static uint32_t JHash3(uint32_t a, uint32_t b, uint32_t c, uint32_t seed)
{
    uint32_t initval = 0xdeadbeef + (3 << 2) + seed;
    a += initval;
    b += initval;
    c += initval;

    c ^= b;
    c -= Rol32(b, 14);
    a ^= c;
    a -= Rol32(c, 11);
    b ^= a;
    b -= Rol32(a, 25);
    c ^= b;
    c -= Rol32(b, 16);
    a ^= c;
    a -= Rol32(c, 4);
    b ^= a;
    b -= Rol32(a, 14);
    c ^= b;
    c -= Rol32(b, 24);

    return c;
}

/** @brief Head of the by-LAN chain that (@p proto, @p ip, @p port) hashes to. */
static uint16_t *LanHead(uint8_t proto, Ipv4Addr ip, NetPort port)
{
    return &g_by_lan[JHash3(ip, port, proto, g_seed) & (NAT_LAN_HEADS - 1)];
}

/** @brief Head of the by-external-port chain that (@p proto, @p ext_port) hashes to. */
static uint16_t *ExtHead(uint8_t proto, NetPort ext_port)
{
    return &g_by_ext[JHash3(ext_port, proto, 0, g_seed) & (NAT_EXT_HEADS - 1)];
}

/** @brief Head of the session chain that (@p map, @p rem_ip) hashes to. */
static uint16_t *SessHead(uint16_t map, Ipv4Addr rem_ip)
{
    return &g_by_sess[JHash3(map, rem_ip, 0, g_seed) & (NAT_SESS_HEADS - 1)];
}

static void NatSweep(void *arg);

void NatInit(void)
{
    memset(g_maps, 0, sizeof g_maps);
    memset(g_sess, 0, sizeof g_sess);
    memset(g_by_lan, 0xFF, sizeof g_by_lan);
    memset(g_by_ext, 0xFF, sizeof g_by_ext);
    memset(g_by_sess, 0xFF, sizeof g_by_sess);
    g_seed = NetRandU32();
    g_drop_full = 0;
    g_drop_noport = 0;
    g_out = 0;
    g_in = 0;
    g_filtered = 0;
    TimerArm(&g_sweep, NetNowMs() + NAT_SWEEP_MS, NatSweep, NULL);
}

/** @brief Index of the mapping for (@p proto, @p lan_ip, @p lan_port), or NAT_NONE. */
static uint16_t MapFindLan(uint8_t proto, Ipv4Addr lan_ip, NetPort lan_port)
{
    for (uint16_t i = *LanHead(proto, lan_ip, lan_port); i != NAT_NONE; i = g_maps[i].next_lan) {
        const NatMapping *m = &g_maps[i];
        if (m->proto == proto && m->lan_ip == lan_ip && m->lan_port == lan_port)
            return i;
    }
    return NAT_NONE;
}

/** @brief Index of the mapping holding @p ext_port for @p proto, or NAT_NONE. */
static uint16_t MapFindExt(uint8_t proto, NetPort ext_port)
{
    for (uint16_t i = *ExtHead(proto, ext_port); i != NAT_NONE; i = g_maps[i].next_ext) {
        const NatMapping *m = &g_maps[i];
        if (m->proto == proto && m->ext_port == ext_port)
            return i;
    }
    return NAT_NONE;
}

/** @brief Index of mapping @p map's session with @p rem_ip, or NAT_NONE. */
static uint16_t SessFind(uint16_t map, Ipv4Addr rem_ip)
{
    for (uint16_t i = *SessHead(map, rem_ip); i != NAT_NONE; i = g_sess[i].next) {
        const NatSession *s = &g_sess[i];
        if (s->mapping == map && s->rem_ip == rem_ip)
            return i;
    }
    return NAT_NONE;
}

/** @brief Picks a free external port for @p proto, preferring @p lan_port; 0 if none is free. */
static NetPort PortPick(uint8_t proto, NetPort lan_port)
{
    uint16_t want = ntohs(lan_port);
    if (want >= NAT_PORT_MIN && want <= NAT_PORT_MAX && MapFindExt(proto, lan_port) == NAT_NONE)
        return lan_port;

    uint32_t range = NAT_PORT_MAX - NAT_PORT_MIN + 1;
    uint32_t start = NetRandU32() % range;
    for (uint32_t k = 0; k < range; k++) {
        NetPort p = htons((uint16_t)(NAT_PORT_MIN + (start + k) % range));
        if (MapFindExt(proto, p) == NAT_NONE)
            return p;
    }
    return 0;
}

/** @brief Creates the mapping for (@p proto, @p lan_ip, @p lan_port); NAT_NONE if full. */
static uint16_t MapNew(uint8_t proto, Ipv4Addr lan_ip, NetPort lan_port)
{
    uint16_t i = 0;
    while (i < NAT_MAPPINGS && g_maps[i].used)
        i++;
    if (i == NAT_MAPPINGS) {
        g_drop_full++;
        return NAT_NONE;
    }
    NetPort ext = PortPick(proto, lan_port);
    if (!ext) {
        g_drop_noport++;
        return NAT_NONE;
    }

    NatMapping *m = &g_maps[i];
    *m = (NatMapping){
        .used = 1,
        .proto = proto,
        .origin = NAT_DYNAMIC,
        .lan_ip = lan_ip,
        .lan_port = lan_port,
        .ext_port = ext,
    };
    uint16_t *lan = LanHead(proto, lan_ip, lan_port);
    m->next_lan = *lan;
    *lan = i;
    uint16_t *ext_head = ExtHead(proto, ext);
    m->next_ext = *ext_head;
    *ext_head = i;
    return i;
}

/** @brief Unlinks mapping @p i from both hash chains and frees it. */
static void MapFree(uint16_t i)
{
    NatMapping *m = &g_maps[i];
    uint16_t *pp = LanHead(m->proto, m->lan_ip, m->lan_port);
    while (*pp != i)
        pp = &g_maps[*pp].next_lan;
    *pp = m->next_lan;
    pp = ExtHead(m->proto, m->ext_port);
    while (*pp != i)
        pp = &g_maps[*pp].next_ext;
    *pp = m->next_ext;
    m->used = 0;
}

/** @brief Unlinks session @p i from its chain, frees it, and drops its mapping's count. */
static void SessUnlink(uint16_t i)
{
    NatSession *s = &g_sess[i];
    uint16_t *pp = SessHead(s->mapping, s->rem_ip);
    while (*pp != i)
        pp = &g_sess[*pp].next;
    *pp = s->next;
    s->used = 0;
    g_maps[s->mapping].sessions--;
}

/** @brief Frees mapping @p m if it is dynamic and has no sessions left. */
static void MapRelease(uint16_t m)
{
    if (g_maps[m].used && g_maps[m].origin == NAT_DYNAMIC && g_maps[m].sessions == 0)
        MapFree(m);
}

/** @brief Frees session @p i, and its mapping if that was the last session. */
static void SessFree(uint16_t i)
{
    uint16_t m = g_sess[i].mapping;
    SessUnlink(i);
    MapRelease(m);
}

/** @brief Frees the evictable session closest to expiry for a new session of @p keep; returns its
 * slot, or NAT_NONE. */
static uint16_t SessEvict(uint16_t keep)
{
    uint32_t now = NetNowMs();
    uint16_t best = NAT_NONE;
    int32_t best_left = 0;
    for (uint16_t i = 0; i < NAT_SESSIONS; i++) {
        const NatSession *s = &g_sess[i];
        if (!s->used || s->state == NAT_SESS_ESTABLISHED)
            continue;
        int32_t left = (int32_t)(s->expire_ms - now);
        if (best == NAT_NONE || left < best_left) {
            best = i;
            best_left = left;
        }
    }
    if (best == NAT_NONE)
        return NAT_NONE;
    uint16_t m = g_sess[best].mapping;
    SessUnlink(best);
    if (m != keep)
        MapRelease(m);
    return best;
}

/** @brief Frees expired sessions and idle dynamic mappings, then re-arms itself. */
static void NatSweep(void *arg)
{
    (void)arg;
    uint32_t now = NetNowMs();
    for (uint16_t i = 0; i < NAT_SESSIONS; i++)
        if (g_sess[i].used && (int32_t)(now - g_sess[i].expire_ms) >= 0)
            SessFree(i);
    for (uint16_t i = 0; i < NAT_MAPPINGS; i++)
        MapRelease(i);
    TimerArm(&g_sweep, now + NAT_SWEEP_MS, NatSweep, NULL);
}

/** @brief Creates mapping @p map's session with @p rem_ip:@p rem_port; NAT_NONE if full. */
static uint16_t SessNew(uint16_t map, Ipv4Addr rem_ip, NetPort rem_port)
{
    uint16_t i = 0;
    while (i < NAT_SESSIONS && g_sess[i].used)
        i++;
    if (i == NAT_SESSIONS)
        i = SessEvict(map);
    if (i == NAT_NONE) {
        g_drop_full++;
        return NAT_NONE;
    }

    NatSession *s = &g_sess[i];
    *s = (NatSession){
        .used = 1,
        .state = NAT_SESS_NEW,
        .mapping = map,
        .rem_ip = rem_ip,
        .rem_port = rem_port,
        .expire_ms = NetNowMs() + NAT_TIMEOUT_MS,
    };
    uint16_t *head = SessHead(map, rem_ip);
    s->next = *head;
    *head = i;
    g_maps[map].sessions++;
    return i;
}

/** @brief Finds or creates the mapping for (@p proto, @p lan_ip, @p lan_port). */
static uint16_t MapGet(uint8_t proto, Ipv4Addr lan_ip, NetPort lan_port)
{
    uint16_t i = MapFindLan(proto, lan_ip, lan_port);
    return i != NAT_NONE ? i : MapNew(proto, lan_ip, lan_port);
}

/** @brief Finds or creates mapping @p map's session with @p rem_ip. */
static uint16_t SessGet(uint16_t map, Ipv4Addr rem_ip, NetPort rem_port)
{
    uint16_t i = SessFind(map, rem_ip);
    return i != NAT_NONE ? i : SessNew(map, rem_ip, rem_port);
}

/** @brief Where the fields NAT rewrites sit in one parsed packet. */
typedef struct {
    IpHeader *ip;       /**< IP header. */
    uint8_t *l4;        /**< Header after the IP header. */
    uint8_t proto;      /**< IP protocol number. */
    uint8_t csum_off;   /**< Offset of the L4 checksum in @c l4. */
    uint8_t src_id_off; /**< Offset of the source port or identifier in @c l4. */
    uint8_t dst_id_off; /**< Offset of the destination port or identifier in @c l4. */
    bool pseudo;        /**< The checksum covers the IP addresses. */
    bool zero_csum;     /**< A checksum of 0 means none (UDP). */
    NetPort src_id;     /**< Source port or identifier, network order. */
    NetPort dst_id;     /**< Destination port or identifier, network order. */
} NatPkt;

/** @brief Fills @p p from @p pkt; false if NAT can't translate it. */
static bool NatParse(uint8_t *pkt, uint16_t len, NatPkt *p, bool inbound)
{
    IpHeader *ip = (IpHeader *)pkt;
    uint8_t hdr_len = (ip->version_ihl & 0x0F) * 4;
    if (hdr_len < sizeof(IpHeader))
        return false;
    if (ntohs(ip->flags_fragment_offset) & IP_FRAG_OFFSET_MASK)
        return false;

    uint8_t need;
    switch (ip->protocol) {
    case IP_PROTO_UDP:
        need = 8;
        *p = (NatPkt){
            .csum_off = 6, .src_id_off = 0, .dst_id_off = 2, .pseudo = true, .zero_csum = true};
        break;
    case IP_PROTO_TCP:
        need = 20;
        *p = (NatPkt){.csum_off = 16, .src_id_off = 0, .dst_id_off = 2, .pseudo = true};
        break;
    case IP_PROTO_ICMP:
        need = 8;
        *p = (NatPkt){.csum_off = 2, .src_id_off = 4, .dst_id_off = 4, .pseudo = false};
        break;
    default:
        return false;
    }
    if (len < hdr_len + need)
        return false;
    if (ip->protocol == IP_PROTO_ICMP && pkt[hdr_len] != (inbound ? 0 : 8))
        return false;

    p->ip = ip;
    p->l4 = pkt + hdr_len;
    p->proto = ip->protocol;
    memcpy(&p->src_id, p->l4 + p->src_id_off, 2);
    memcpy(&p->dst_id, p->l4 + p->dst_id_off, 2);
    return true;
}

/** @brief Session lifetime for @p proto in @p state, in milliseconds. */
static uint32_t NatTimeout(uint8_t proto, uint8_t state)
{
    switch (proto) {
    case IP_PROTO_ICMP:
        return 60000U;
    case IP_PROTO_TCP:
        return state == NAT_SESS_ESTABLISHED ? 7440000U : NAT_TIMEOUT_MS;
    case IP_PROTO_UDP:
    default:
        return NAT_TIMEOUT_MS;
    }
}

/** @brief Updates @p s's TCP state from @p p's flags and refreshes its expiry. */
static void NatTrack(const NatPkt *p, NatSession *s, bool inbound)
{
    uint8_t old = s->state;

    if (p->proto == IP_PROTO_TCP) {
        uint8_t f = p->l4[13];

        if (f & TCP_RST)
            s->state = NAT_SESS_CLOSING;
        else if (inbound && s->state == NAT_SESS_NEW &&
                 (f & (TCP_SYN | TCP_ACK)) == (TCP_SYN | TCP_ACK))
            s->state = NAT_SESS_ESTABLISHED;

        if (f & TCP_FIN)
            s->fin |= inbound ? NAT_FIN_IN : NAT_FIN_OUT;
        if (s->fin == (NAT_FIN_IN | NAT_FIN_OUT))
            s->state = NAT_SESS_CLOSING;
    }

    if (s->state == NAT_SESS_CLOSING) {
        if (old != NAT_SESS_CLOSING)
            s->expire_ms = NetNowMs() + 240000u;
        return;
    }
    if (inbound && p->proto != IP_PROTO_TCP)
        return;
    s->expire_ms = NetNowMs() + NatTimeout(p->proto, s->state);
}

/** @brief Rewrites the source (or, if @p dst, the destination) address and id, patching the
 * checksum. */
static void NatRewrite(const NatPkt *p, bool dst, Ipv4Addr new_addr, NetPort new_id)
{
    uint8_t *addr_at =
        (uint8_t *)p->ip + (dst ? offsetof(IpHeader, dst_ip) : offsetof(IpHeader, src_ip));
    uint8_t *id_at = p->l4 + (dst ? p->dst_id_off : p->src_id_off);
    uint8_t *csum_at = p->l4 + p->csum_off;

    Ipv4Addr old_addr;
    NetPort old_id;
    uint16_t csum;
    memcpy(&old_addr, addr_at, 4);
    memcpy(&old_id, id_at, 2);
    memcpy(&csum, csum_at, 2);

    if (!(p->zero_csum && csum == 0)) {
        if (p->pseudo)
            CsumAdjust32(&csum, old_addr, new_addr);
        CsumAdjust16(&csum, old_id, new_id);
        if (p->zero_csum && csum == 0)
            csum = 0xFFFF;
        memcpy(csum_at, &csum, 2);
    }

    memcpy(addr_at, &new_addr, 4);
    memcpy(id_at, &new_id, 2);
}

bool NatOutbound(const NetInterface *out, uint8_t *pkt, uint16_t len)
{
    NatPkt p;
    if (!NatParse(pkt, len, &p, false))
        return false;

    uint16_t m = MapGet(p.proto, p.ip->src_ip, p.src_id);
    if (m == NAT_NONE)
        return false;
    uint16_t s = SessGet(m, p.ip->dst_ip, p.proto == IP_PROTO_ICMP ? 0 : p.dst_id);
    if (s == NAT_NONE)
        return false;
    NatTrack(&p, &g_sess[s], false);

    NatRewrite(&p, false, out->ip, g_maps[m].ext_port);
    g_out++;
    return true;
}

/** @brief Translates an inbound ICMP error about a NAT flow back to its LAN host. */
static NatVerdict NatInboundError(uint8_t *pkt, uint16_t len, uint8_t hdr_len)
{
    IpHeader *ip = (IpHeader *)pkt;
    uint8_t *icmp = pkt + hdr_len;
    if (len < hdr_len + 8 + sizeof(IpHeader))
        return NAT_LOCAL;
    IpHeader *q = (IpHeader *)(icmp + 8);
    uint8_t qhl = (q->version_ihl & 0x0F) * 4;
    if (qhl < sizeof(IpHeader) || len < hdr_len + 8 + qhl + 8)
        return NAT_LOCAL;
    uint8_t *ql4 = icmp + 8 + qhl;

    uint8_t id_off;
    switch (q->protocol) {
    case IP_PROTO_UDP:
    case IP_PROTO_TCP:
        id_off = 0;
        break;
    case IP_PROTO_ICMP:
        if (ql4[0] != ICMP_ECHO_REQUEST)
            return NAT_LOCAL;
        id_off = 4;
        break;
    default:
        return NAT_LOCAL;
    }

    Ipv4Addr wan = ip->dst_ip;
    NetPort ext;
    memcpy(&ext, ql4 + id_off, 2);
    if (q->src_ip != wan)
        return NAT_LOCAL;
    uint16_t m = MapFindExt(q->protocol, ext);
    if (m == NAT_NONE)
        return NAT_LOCAL;
    if (SessFind(m, q->dst_ip) == NAT_NONE) {
        g_filtered++;
        return NAT_DROP;
    }
    Ipv4Addr lan_ip = g_maps[m].lan_ip;
    NetPort lan_port = g_maps[m].lan_port;

    uint16_t csum;
    if (q->protocol == IP_PROTO_UDP) {
        memcpy(&csum, ql4 + 6, 2);
        if (csum != 0) {
            CsumAdjust32(&csum, wan, lan_ip);
            CsumAdjust16(&csum, ext, lan_port);
            if (csum == 0)
                csum = 0xFFFF;
            memcpy(ql4 + 6, &csum, 2);
        }
    } else if (q->protocol == IP_PROTO_ICMP) {
        memcpy(&csum, ql4 + 2, 2);
        CsumAdjust16(&csum, ext, lan_port);
        memcpy(ql4 + 2, &csum, 2);
    }
    memcpy(ql4 + id_off, &lan_port, 2);

    csum = q->header_checksum;
    CsumAdjust32(&csum, wan, lan_ip);
    q->header_checksum = csum;
    q->src_ip = lan_ip;
    ip->dst_ip = lan_ip;

    memset(icmp + 2, 0, 2);
    csum = htons(InetChecksum(icmp, len - hdr_len));
    memcpy(icmp + 2, &csum, 2);
    g_in++;
    return NAT_FORWARD;
}

NatVerdict NatInbound(uint8_t *pkt, uint16_t len)
{
    IpHeader *ip = (IpHeader *)pkt;
    uint8_t hdr_len = (ip->version_ihl & 0x0F) * 4;
    if (ip->protocol == IP_PROTO_ICMP && hdr_len >= sizeof(IpHeader) && len > hdr_len &&
        !(ntohs(ip->flags_fragment_offset) & IP_FRAG_OFFSET_MASK) &&
        (pkt[hdr_len] == ICMP_DEST_UNREACH || pkt[hdr_len] == ICMP_TIME_EXCEEDED))
        return NatInboundError(pkt, len, hdr_len);

    NatPkt p;
    if (!NatParse(pkt, len, &p, true))
        return NAT_LOCAL;

    uint16_t m = MapFindExt(p.proto, p.dst_id);
    if (m == NAT_NONE)
        return NAT_LOCAL;
    uint16_t s = SessFind(m, p.ip->src_ip);
    if (s == NAT_NONE) {
        g_filtered++;
        return NAT_DROP;
    }
    NatTrack(&p, &g_sess[s], true);

    NatRewrite(&p, true, g_maps[m].lan_ip, g_maps[m].lan_port);
    g_in++;
    return NAT_FORWARD;
}

bool NatEntryAt(uint32_t from, NetdNatEntry *out)
{
    uint32_t now = NetNowMs();
    for (uint32_t i = from; i < NAT_SESSIONS; i++) {
        const NatSession *s = &g_sess[i];
        if (!s->used)
            continue;
        const NatMapping *m = &g_maps[s->mapping];
        memset(out, 0, sizeof(*out));
        out->index = i;
        out->proto = m->proto;
        out->origin = m->origin;
        out->state = s->state;
        out->lan_ip = m->lan_ip;
        out->lan_port = ntohs(m->lan_port);
        out->ext_port = ntohs(m->ext_port);
        out->rem_ip = s->rem_ip;
        out->rem_port = ntohs(s->rem_port);
        out->expires_ms = (int32_t)(s->expire_ms - now) > 0 ? s->expire_ms - now : 0;
        return true;
    }
    return false;
}

void NatStatsGet(NetdNatStats *out)
{
    memset(out, 0, sizeof(*out));
    out->out = g_out;
    out->in = g_in;
    out->filtered = g_filtered;
    out->no_port = g_drop_noport;
    out->full = g_drop_full;
    for (unsigned i = 0; i < NAT_SESSIONS; i++)
        out->sessions += g_sess[i].used;
    for (unsigned i = 0; i < NAT_MAPPINGS; i++)
        out->mappings += g_maps[i].used;
}
