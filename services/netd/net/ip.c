#include "../common/netif.h"
#include "../link/arp.h"
#include "../link/eth.h"
#include "../transport/tcp.h"
#include "../transport/udp.h"
#include "icmp.h"
#include "ip.h"
#include "route.h"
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

static bool IsSubnetBroadcast(Ipv4Addr ip)
{
    for (int i = 0; i < NETIF_MAX; i++) {
        const NetInterface *n = &netifs[i];
        if (NetifAttached(n) && n->ip && ip == NetifBroadcast(n))
            return true;
    }
    return false;
}

static void IpForward(NetInterface *in, const uint8_t *pkt, uint16_t len)
{
    const IpHeader *hdr = (const IpHeader *)pkt;
    Ipv4Addr dst = hdr->dst_ip;
    Ipv4Addr src = hdr->src_ip;
    uint8_t hdr_len = (hdr->version_ihl & 0x0F) * 4;

    if (in == &netif_lo || !(in->flags & NETD_IF_F_FORWARD))
        return;
    if (dst == 0 || dst == BROADCAST_IP || Ipv4IsMulticast(dst) || Ipv4IsLoopback(dst) ||
        IsSubnetBroadcast(dst))
        return;
    if (src == 0 || src == BROADCAST_IP || Ipv4IsMulticast(src) || Ipv4IsLoopback(src) ||
        NetifByIp(src))
        return;
    if (hdr->ttl <= 1) {
        IcmpSendError(ICMP_TIME_EXCEEDED, 0, 0, pkt, len);
        return;
    }
    if (len > NIC_MTU) {
        if (ntohs(hdr->flags_fragment_offset) & IP_FLAG_DF) {
            IcmpSendError(ICMP_DEST_UNREACH, ICMP_DEST_UNREACH_FRAG, NIC_MTU, pkt, len);
        }
        return;
    }

    TxFrame f;
    Err rc = TxFrameRoute(&f, dst, sizeof(EthHdr));
    if (rc != ZUZU_OK) {
        if (rc == ERR_NOENT) {
            IcmpSendError(ICMP_DEST_UNREACH, ICMP_DEST_UNREACH_NET, 0, pkt, len);
        }
        return;
    }
    uint8_t *out = TxFrameAppend(&f, len);
    if (!out)
        return;
    memcpy(out, pkt, len);
    IpHeader *h = (IpHeader *)out;
    h->ttl--;
    h->header_checksum = 0;
    h->header_checksum = htons(InetChecksum(out, hdr_len));
    ArpSendFrame(f.next_hop, ETH_TYPE_IP, &f);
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
    if (len < hdr_len || ntohs(hdr->total_length) < hdr_len || ntohs(hdr->total_length) > len) {
        return; // anomalies with length?
    }

    uint16_t cs = InetChecksum(data, hdr_len);
    bool local = nif == &netif_lo || hdr->dst_ip == BROADCAST_IP ||
                 hdr->dst_ip == NetifBroadcast(nif) || NetifByIp(hdr->dst_ip) != NULL;
    if (cs) {
        return;
    }
    if (!local) {
        IpForward(nif, data, ntohs(hdr->total_length));
        return;
    }

    /* Header is valid and addressed to us so it's safe to cache the L2/L3
       mapping of the sender. */
    if (nif != &netif_lo)
        ArpLearn(nif, hdr->src_ip, src_mac);

    if (ntohs(hdr->flags_fragment_offset) & IP_FLAG_MF ||
        ntohs(hdr->flags_fragment_offset) & 0x1FFF) {
        return; // no reassembly
    }

    uint8_t *payload = data + hdr_len;
    size_t payload_len = ntohs(hdr->total_length) - hdr_len;
    switch (hdr->protocol) {
    case IP_PROTO_ICMP:
        IcmpRx(payload, payload_len, hdr->src_ip);
        break;
    case IP_PROTO_UDP:
        if (!UdpRecv(payload, payload_len, hdr->src_ip, hdr->dst_ip) && NetifByIp(hdr->dst_ip))
            IcmpSendError(ICMP_DEST_UNREACH, ICMP_DEST_UNREACH_PORT, 0, data, len);
        break;
    case IP_PROTO_TCP:
        TcpRx(hdr->src_ip, hdr->dst_ip, payload, payload_len);
        break;
    default:
        return;
    }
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
        return ERR_OVERFLOW; /* TODO: fragment here when DF is clear */

    IpHeader *hdr = (IpHeader *)TxFramePrepend(f, sizeof(IpHeader));
    if (!hdr)
        return ERR_OVERFLOW;

    hdr->version_ihl = 0x45;
    hdr->dscp_ecn = 0;
    hdr->total_length = htons(sizeof(IpHeader) + payload_len);
    hdr->identification = htons(id_counter++);
    hdr->flags_fragment_offset = htons(IP_FLAG_DF);
    hdr->ttl = 64;
    hdr->protocol = protocol;
    hdr->header_checksum = 0;
    hdr->src_ip = src_ip;
    hdr->dst_ip = dst_ip;
    hdr->header_checksum = htons(InetChecksum((uint8_t *)hdr, sizeof(IpHeader)));

    if (f->nif == &netif_lo) {
        MacAddr none = {0};
        return EthSendFrame(f, none, ETH_TYPE_IP);
    }

    ArpSendFrame(f->next_hop, ETH_TYPE_IP, f);
    return ZUZU_OK;
}

int IpTx(uint8_t *payload, uint16_t payload_len, Ipv4Addr src_ip, Ipv4Addr dst_ip, uint8_t protocol)
{
    if ((size_t)sizeof(IpHeader) + payload_len > NIC_MTU)
        return ERR_OVERFLOW; /* TODO: fragment here when DF is clear */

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
