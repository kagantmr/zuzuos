#include "ipv4/nat.h"
#include "base/globals.h"
#include "base/netrand.h"
#include "ipv4/ip.h"
#include <convert.h>
#include <string.h>

#define NAT_LAN_HEADS 256
#define NAT_EXT_HEADS 256
#define NAT_SESS_HEADS 512
#define NAT_TIMEOUT_MS 120000u

static NatMapping g_maps[NAT_MAPPINGS];
static NatSession g_sess[NAT_SESSIONS];

static uint16_t g_by_lan[NAT_LAN_HEADS];
static uint16_t g_by_ext[NAT_EXT_HEADS];
static uint16_t g_by_sess[NAT_SESS_HEADS];
static uint32_t g_seed;

static uint32_t g_drop_full;
static uint32_t g_drop_noport;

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

/** @brief Creates mapping @p map's session with @p rem_ip:@p rem_port; NAT_NONE if full. */
static uint16_t SessNew(uint16_t map, Ipv4Addr rem_ip, NetPort rem_port)
{
    uint16_t i = 0;
    while (i < NAT_SESSIONS && g_sess[i].used)
        i++;
    if (i == NAT_SESSIONS) {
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

bool NatOutbound(const NetInterface *out, uint8_t *pkt, uint16_t len)
{
    const IpHeader *ip = (const IpHeader *)pkt;
    bool udp = ip->protocol == IP_PROTO_UDP;
    bool tcp = ip->protocol == IP_PROTO_TCP;
    uint8_t hdr_len = (ip->version_ihl & 0x0F) * 4;
    if (hdr_len < sizeof(IpHeader))
        return false;
    if (!tcp && !udp)
        return false;

    uint16_t need = udp ? 8 : 20;
    if (len < hdr_len + need)
        return false;

    if (ntohs(ip->flags_fragment_offset) & IP_FRAG_OFFSET_MASK)
        return false;

    uint8_t *l4 = pkt + hdr_len;
    Ipv4Addr src_ip = ip->src_ip;
    Ipv4Addr dst_ip = ip->dst_ip;
    NetPort src_port, dst_port;
    memcpy(&src_port, l4 + 0, 2);
    memcpy(&dst_port, l4 + 2, 2);

    uint16_t m = MapGet(ip->protocol, src_ip, src_port);
    if (m == NAT_NONE)
        return false;
    uint16_t s = SessGet(m, dst_ip, dst_port);
    if (s == NAT_NONE)
        return false;

    g_sess[s].expire_ms = NetNowMs() + NAT_TIMEOUT_MS;
    Ipv4Addr new_ip = out->ip;
    NetPort new_port = g_maps[m].ext_port;
    uint8_t *csum_at = l4 + (udp ? 6 : 16);
    uint16_t csum;
    memcpy(&csum, csum_at, 2);

    bool skip = udp && csum == 0;
    if (!skip) {
        CsumAdjust32(&csum, src_ip, new_ip);
        CsumAdjust16(&csum, src_port, new_port);
        if (udp && csum == 0)
            csum = 0xFFFF;
        memcpy(csum_at, &csum, 2);
    }

    memcpy(&((IpHeader *)pkt)->src_ip, &new_ip, 4);
    memcpy(l4 + 0, &new_port, 2);
    return true;
}

NatVerdict NatInbound(uint8_t *pkt, uint16_t len)
{
    IpHeader *ip = (IpHeader *)pkt;
    bool udp = ip->protocol == IP_PROTO_UDP;
    bool tcp = ip->protocol == IP_PROTO_TCP;
    uint8_t hdr_len = (ip->version_ihl & 0x0F) * 4;

    if (!udp && !tcp)
        return NAT_LOCAL;
    if (hdr_len < sizeof(IpHeader) || len < hdr_len + (udp ? 8 : 20))
        return NAT_LOCAL;
    if (ntohs(ip->flags_fragment_offset) & IP_FRAG_OFFSET_MASK)
        return NAT_LOCAL;

    uint8_t *l4 = pkt + hdr_len;
    NetPort dst_port;
    memcpy(&dst_port, l4 + 2, 2);

    uint16_t m = MapFindExt(ip->protocol, dst_port);
    if (m == NAT_NONE)
        return NAT_LOCAL;

    uint16_t s = SessFind(m, ip->src_ip);
    if (s == NAT_NONE)
        return NAT_DROP;
    g_sess[s].expire_ms = NetNowMs() + NAT_TIMEOUT_MS;

    Ipv4Addr old_ip = ip->dst_ip;
    Ipv4Addr new_ip = g_maps[m].lan_ip;
    NetPort new_port = g_maps[m].lan_port;

    uint8_t *csum_at = l4 + (udp ? 6 : 16);
    uint16_t csum;
    memcpy(&csum, csum_at, 2);
    if (!(udp && csum == 0)) {
        CsumAdjust32(&csum, old_ip, new_ip);
        CsumAdjust16(&csum, dst_port, new_port);
        if (udp && csum == 0)
            csum = 0xFFFF;
        memcpy(csum_at, &csum, 2);
    }

    memcpy(&ip->dst_ip, &new_ip, 4);
    memcpy(l4 + 2, &new_port, 2);
    return NAT_FORWARD;
}
