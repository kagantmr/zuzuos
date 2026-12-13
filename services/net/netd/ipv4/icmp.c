#include "ipv4/icmp.h"
#include "ipv4/ip.h"
#include <convert.h>
#include <malloc.h>
#include <stdio.h>
#include <util/log.h>
#include "netif/netif.h"
#include "base/globals.h"
#include <string.h>

#define LOG_TAG "netd"

void IcmpRx(uint8_t *payload, size_t payload_len, Ipv4Addr src_ip)
{
    if (payload_len < 8 || !payload) {
        return;
    }
    IcmpHdr *hdr = (IcmpHdr *)payload;
    switch (hdr->type) {
    case ICMP_ECHO_REPLY: {
        LOG_DEBUG(LOG_TAG, "ICMP echo reply from %u.%u.%u.%u", IP4(src_ip));
        break;
    }
    case ICMP_ECHO_REQUEST: {
        if (InetChecksum(payload, payload_len) != 0) {
            return;
        }

        static RateLimiter echo_reply_rl;
        if (!RateAllow(&echo_reply_rl, 16, 32)) {
            return; /* flood guard: drop excess echo requests */
        }

        uint8_t *reply = malloc(payload_len);
        if (!reply) {
            return;
        }
        memcpy(reply, payload, payload_len);

        IcmpHdr *reply_hdr = (IcmpHdr *)reply;
        reply_hdr->type = ICMP_ECHO_REPLY;
        reply_hdr->checksum = 0;
        reply_hdr->checksum = htons(InetChecksum(reply, payload_len));

        Ipv4Addr from = NetifSource(NetifRoute(src_ip), src_ip);
        if (IpTx(reply, payload_len, from, src_ip, IP_PROTO_ICMP) != ZUZU_OK)
            LOG_WARN(LOG_TAG, "echo reply to %u.%u.%u.%u dropped (oversize?)", IP4(src_ip));
        free(reply);
        break;
    }

    default: {
        break;
    }
    }
}

void IcmpSendError(uint8_t type, uint8_t code, uint16_t mtu, const uint8_t *orig, uint16_t orig_len)
{
    const IpHeader *ip = (const IpHeader *)orig;
    uint8_t hdr_len = (ip->version_ihl & 0x0F) * 4;
    if (orig_len < hdr_len)
        return;

    Ipv4Addr src = ip->src_ip;
    Ipv4Addr dst = ip->dst_ip;
    if (src == 0 || src == BROADCAST_IP || Ipv4IsMulticast(src) || Ipv4IsLoopback(src))
        return;
    if (dst == BROADCAST_IP || Ipv4IsMulticast(dst))
        return;
    if (ntohs(ip->flags_fragment_offset) & 0x1FFF)
        return;
    if (ip->protocol == IP_PROTO_ICMP && orig_len > hdr_len) {
        uint8_t inner = orig[hdr_len];
        if (inner != ICMP_ECHO_REQUEST && inner != ICMP_ECHO_REPLY)
            return;
    }

    static RateLimiter err_rl;
    if (!RateAllow(&err_rl, 16, 32))
        return;

    uint8_t msg[sizeof(IcmpHdr) + 60 + 8];
    uint16_t body = (uint16_t)(hdr_len + MIN(8, orig_len - hdr_len));
    IcmpHdr *h = (IcmpHdr *)msg;
    h->type = type;
    h->code = code;
    h->checksum = 0;
    h->identifier = 0;
    h->sequence = htons(mtu);
    memcpy(msg + sizeof(IcmpHdr), orig, body);

    uint16_t n = (uint16_t)(sizeof(IcmpHdr) + body);
    h->checksum = htons(InetChecksum(msg, n));

    Ipv4Addr from = NetifSource(NetifRoute(src), src);
    IpTx(msg, n, from, src, IP_PROTO_ICMP);
}
