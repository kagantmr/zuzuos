#include "ipv4/ip.h"
#include "ipv4/arp.h"
#include "ipv4/icmp.h"
#include "ipv4/nat.h"
#include "ipv4/reasm.h"
#include "ipv4/route.h"
#include "netif/eth.h"
#include "netif/netif.h"
#include "tcp/tcp.h"
#include "udp/udp.h"
#include <convert.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>

static int id_counter = 0;

/* Accumulate big-endian 16-bit words of "data" into "accum" without folding, so
   that several non-contiguous regions (e.g. a pseudo-header + segment) can be
   summed together. Each region passed in must have an even length except the
   last, otherwise the trailing-byte padding misaligns the following region. */
uint32_t InetCsumPartial(const uint8_t *data, size_t len, uint32_t accum)
{
    size_t i = 0;
    for (; i + 1 < len; i += 2) {
        accum += (data[i] << 8) | data[i + 1];
    }
    if (len & 1) {
        accum += (uint32_t)data[len - 1] << 8;
    }
    return accum;
}

/* Fold a partial sum down to 16 bits and take the one's complement. */
uint16_t InetCsumFold(uint32_t accum)
{
    while (accum >> 16) {
        accum = (accum & 0xFFFF) + (accum >> 16);
    }
    return (uint16_t)~accum;
}

uint16_t InetChecksum(uint8_t *data, size_t len)
{
    return InetCsumFold(InetCsumPartial(data, len, 0));
}

void CsumAdjust16(uint16_t *csum, uint16_t old_v, uint16_t new_v)
{
    uint32_t s = (uint16_t)~*csum + (uint16_t)~old_v + new_v;
    s = (s & 0xFFFF) + (s >> 16);
    s = (s & 0xFFFF) + (s >> 16);
    *csum = (uint16_t)~s;
}

void CsumAdjust32(uint16_t *csum, uint32_t old_v, uint32_t new_v)
{
    CsumAdjust16(csum, (uint16_t)old_v, (uint16_t)new_v);
    CsumAdjust16(csum, (uint16_t)(old_v >> 16), (uint16_t)(new_v >> 16));
}

/** @brief Fills a 20-byte IP header for a @p payload_len byte payload, DF as given. */
static void IpFillHeader(IpHeader *hdr, Ipv4Addr src_ip, Ipv4Addr dst_ip, uint8_t protocol,
                         uint16_t payload_len, bool df)
{
    hdr->version_ihl = 0x45;
    hdr->dscp_ecn = 0;
    hdr->total_length = htons((uint16_t)(sizeof(IpHeader) + payload_len));
    hdr->identification = htons(id_counter++);
    hdr->flags_fragment_offset = htons(df ? IP_FLAG_DF : 0);
    hdr->ttl = 64;
    hdr->protocol = protocol;
    hdr->header_checksum = 0;
    hdr->src_ip = src_ip;
    hdr->dst_ip = dst_ip;
    hdr->header_checksum = htons(InetChecksum((uint8_t *)hdr, sizeof(IpHeader)));
}

/** @brief Hands a built IP frame to lo or to ARP for its next hop. */
static int IpOutput(TxFrame *f)
{
    if (f->nif == &netif_lo) {
        MacAddr none = {0};
        return EthSendFrame(f, none, ETH_TYPE_IP);
    }
    ArpSendFrame(f->next_hop, ETH_TYPE_IP, f);
    return ZUZU_OK;
}

bool IpIsSubnetBroadcast(Ipv4Addr ip)
{
    for (int i = 0; i < NETIF_MAX; i++) {
        const NetInterface *n = &netifs[i];
        if (NetifAttached(n) && n->ip && ip == NetifBroadcast(n))
            return true;
    }
    return false;
}

/** @brief Forwards one whole datagram out of @p out, translating it when @p nat is set. */
static void IpForwardOne(const NetInterface *out, bool nat, const uint8_t *pkt, uint16_t len)
{
    const IpHeader *hdr = (const IpHeader *)pkt;
    uint8_t hdr_len = (hdr->version_ihl & 0x0F) * 4;

    if (len > NIC_MTU) {
        if (ntohs(hdr->flags_fragment_offset) & IP_FLAG_DF) {
            IcmpSendError(ICMP_DEST_UNREACH, ICMP_DEST_UNREACH_FRAG, NIC_MTU, pkt, len);
            return;
        }
        if (hdr_len != sizeof(IpHeader))
            return;
        uint8_t *copy = malloc(len);
        if (!copy)
            return;
        memcpy(copy, pkt, len);
        IpHeader *h = (IpHeader *)copy;
        h->ttl--;
        if (nat && !NatOutbound(out, copy, len)) {
            free(copy);
            return;
        }
        h->header_checksum = 0;
        h->header_checksum = htons(InetChecksum(copy, hdr_len));
        if (IpFragmentSend(copy, len) == ERR_NOENT)
            IcmpSendError(ICMP_DEST_UNREACH, ICMP_DEST_UNREACH_NET, 0, pkt, len);
        free(copy);
        return;
    }

    TxFrame f;
    Err rc = TxFrameRoute(&f, hdr->dst_ip, sizeof(EthHdr));
    if (rc != ZUZU_OK) {
        if (rc == ERR_NOENT) {
            IcmpSendError(ICMP_DEST_UNREACH, ICMP_DEST_UNREACH_NET, 0, pkt, len);
        }
        return;
    }
    uint8_t *o = TxFrameAppend(&f, len);
    if (!o)
        return;
    memcpy(o, pkt, len);
    IpHeader *h = (IpHeader *)o;
    h->ttl--;
    if (nat && !NatOutbound(f.nif, o, len))
        return;
    h->header_checksum = 0;
    h->header_checksum = htons(InetChecksum(o, hdr_len));
    ArpSendFrame(f.next_hop, ETH_TYPE_IP, &f);
}

/** @brief Validates a transit datagram and forwards it, reassembling fragments bound for NAT. */
static void IpForward(NetInterface *in, const uint8_t *pkt, uint16_t len)
{
    const IpHeader *hdr = (const IpHeader *)pkt;
    Ipv4Addr dst = hdr->dst_ip;
    Ipv4Addr src = hdr->src_ip;

    if (in == &netif_lo || !(in->flags & NET_IF_F_FORWARD))
        return;
    if (dst == 0 || dst == BROADCAST_IP || Ipv4IsMulticast(dst) || Ipv4IsLoopback(dst) ||
        IpIsSubnetBroadcast(dst))
        return;
    if (src == 0 || src == BROADCAST_IP || Ipv4IsMulticast(src) || Ipv4IsLoopback(src) ||
        NetifByIp(src))
        return;
    if (hdr->ttl <= 1) {
        IcmpSendError(ICMP_TIME_EXCEEDED, 0, 0, pkt, len);
        return;
    }

    const Route *r = RouteLookup(dst);
    if (!r) {
        IcmpSendError(ICMP_DEST_UNREACH, ICMP_DEST_UNREACH_NET, 0, pkt, len);
        return;
    }
    bool nat = (r->nif->flags & NET_IF_F_NAT) && r->nif != in;

    uint8_t *whole = NULL;
    if (nat && (ntohs(hdr->flags_fragment_offset) & (IP_FLAG_MF | IP_FRAG_OFFSET_MASK))) {
        whole = ReasmInput(pkt, len, &len);
        if (!whole)
            return;
        pkt = whole;
    }
    IpForwardOne(r->nif, nat, pkt, len);
    free(whole);
}

void IpRx(NetInterface *nif, uint8_t *data, uint16_t len, const uint8_t *src_mac)
{
    if (len < 20) {
        return;
    }
    IpHeader *hdr = (IpHeader *)data;

    if ((hdr->version_ihl & (0xF0)) != 0x40) {
        return; // we accept ipv4 only (for now)
    }
    uint8_t hdr_len = (hdr->version_ihl & (0x0F)) * 4;
    uint16_t total_len = ntohs(hdr->total_length);
    if (len < hdr_len || total_len < hdr_len || total_len > len) {
        return; // anomalies with length?
    }

    uint16_t cs = InetChecksum(data, hdr_len);
    bool local = nif == &netif_lo || hdr->dst_ip == BROADCAST_IP ||
                 hdr->dst_ip == NetifBroadcast(nif) || NetifByIp(hdr->dst_ip) != NULL;
    if (cs) {
        return;
    }

    if (!local) {
        if (!(nif->flags & NET_IF_F_NAT))
            IpForward(nif, data, total_len);
        return;
    }

    /* Header is valid and addressed to us so it's safe to cache the L2/L3
       mapping of the sender. */
    if (nif != &netif_lo && hdr->src_ip)
        ArpLearn(nif, hdr->src_ip, src_mac);

    uint8_t *whole = NULL;
    if (ntohs(hdr->flags_fragment_offset) & (IP_FLAG_MF | IP_FRAG_OFFSET_MASK)) {
        whole = ReasmInput(data, total_len, &total_len);
        if (!whole)
            return;
        data = whole;
        hdr = (IpHeader *)whole;
        hdr_len = (hdr->version_ihl & 0x0F) * 4;
    }

    NetInterface *wan = NetifByIp(hdr->dst_ip);
    if (wan && (wan->flags & NET_IF_F_NAT)) {
        NatVerdict v = NatInbound(data, total_len);
        if (v == NAT_FORWARD)
            IpForward(nif, data, total_len);
        if (v != NAT_LOCAL) {
            free(whole);
            return;
        }
    }

    uint8_t *payload = data + hdr_len;
    size_t payload_len = total_len - hdr_len;
    switch (hdr->protocol) {
    case IP_PROTO_ICMP:
        IcmpRx(payload, payload_len, hdr->src_ip);
        break;
    case IP_PROTO_UDP:
        if (!UdpRecv(nif, payload, payload_len, hdr->src_ip, hdr->dst_ip) && NetifByIp(hdr->dst_ip))
            IcmpSendError(ICMP_DEST_UNREACH, ICMP_DEST_UNREACH_PORT, 0, data, total_len);
        break;
    case IP_PROTO_TCP:
        TcpRx(hdr->src_ip, hdr->dst_ip, payload, payload_len);
        break;
    default:
        break;
    }
    free(whole);
}

int IpSend(TxFrame *f, Ipv4Addr src_ip, Ipv4Addr dst_ip, uint8_t protocol)
{
    /* RFC 1122 3.2.1.3: never originate a unicast datagram from 0.0.0.0. Until
       an address is configured (DHCP bound) src_ip is 0, so only broadcast
       bootstrap traffic (DHCP) may leave. Abandoning the builder's reserved tx
       slot here costs nothing -- head only advances on commit. */
    if (dst_ip != BROADCAST_IP && src_ip == 0)
        return ERR_SYSDOWN;

    /* The L4 header + payload are already in the builder; prepend the IP
       header in front of them without copying anything. */
    uint16_t payload_len = TxFrameLen(f);
    if ((size_t)sizeof(IpHeader) + payload_len > NIC_MTU)
        return ERR_OVERFLOW;

    IpHeader *hdr = (IpHeader *)TxFramePrepend(f, sizeof(IpHeader));
    if (!hdr)
        return ERR_OVERFLOW;
    IpFillHeader(hdr, src_ip, dst_ip, protocol, payload_len, true);
    return IpOutput(f);
}

int IpFragmentSend(const uint8_t *dgram, uint16_t len)
{
    const IpHeader *ip = (const IpHeader *)dgram;
    uint8_t hlen = (ip->version_ihl & 0x0F) * 4;
    uint16_t frag = ntohs(ip->flags_fragment_offset);
    if (frag & IP_FLAG_DF)
        return ERR_OVERFLOW;
    uint16_t base = frag & IP_FRAG_OFFSET_MASK;
    bool orig_mf = frag & IP_FLAG_MF;
    uint32_t payload = len - hlen;
    uint32_t chunk = (NIC_MTU - hlen) & ~7u;

    for (uint32_t p = 0; p < payload; p += chunk) {
        uint32_t m = MIN(chunk, payload - p);
        bool last = p + m >= payload;
        TxFrame f;
        int rc = TxFrameRoute(&f, ip->dst_ip, sizeof(EthHdr));
        if (rc != ZUZU_OK)
            return rc;
        uint8_t *out = TxFrameAppend(&f, (uint16_t)(hlen + m));
        if (!out)
            return ERR_OVERFLOW;
        memcpy(out, dgram, hlen);
        memcpy(out + hlen, dgram + hlen + p, m);
        IpHeader *h = (IpHeader *)out;
        uint16_t flags = (!last || orig_mf) ? IP_FLAG_MF : 0;
        h->total_length = htons((uint16_t)(hlen + m));
        h->flags_fragment_offset = htons((uint16_t)((base + p / 8u) | flags));
        h->header_checksum = 0;
        h->header_checksum = htons(InetChecksum(out, hlen));
        rc = IpOutput(&f);
        if (rc != ZUZU_OK)
            return rc;
    }
    return ZUZU_OK;
}

int IpTx(uint8_t *payload, uint16_t payload_len, Ipv4Addr src_ip, Ipv4Addr dst_ip, uint8_t protocol)
{
    if ((size_t)sizeof(IpHeader) + payload_len > NIC_MTU) {
        if (dst_ip != BROADCAST_IP && src_ip == 0)
            return ERR_SYSDOWN;
        uint32_t whole = sizeof(IpHeader) + (uint32_t)payload_len;
        if (whole > UINT16_MAX)
            return ERR_OVERFLOW;
        uint8_t *dgram = malloc(whole);
        if (!dgram)
            return ERR_NOMEM;
        IpFillHeader((IpHeader *)dgram, src_ip, dst_ip, protocol, payload_len, false);
        memcpy(dgram + sizeof(IpHeader), payload, payload_len);
        int rc = IpFragmentSend(dgram, (uint16_t)whole);
        free(dgram);
        return rc;
    }

    /* Reserve room for the Ethernet + IP headers in front of the payload, then
       copy the caller's payload once into its final position in the slot. */
    TxFrame f;
    int rc = TxFrameRoute(&f, dst_ip, sizeof(EthHdr) + sizeof(IpHeader));
    if (rc != ZUZU_OK)
        return rc;

    void *dst = TxFrameAppend(&f, payload_len);
    if (!dst)
        return ERR_OVERFLOW;
    memcpy(dst, payload, payload_len);

    return IpSend(&f, src_ip, dst_ip, protocol);
}
