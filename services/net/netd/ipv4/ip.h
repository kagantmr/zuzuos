#ifndef IP_H
#define IP_H

#include "base/globals.h"
#include "base/txframe.h"
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t version_ihl;
    uint8_t dscp_ecn;
    uint16_t total_length;
    uint16_t identification;
    uint16_t flags_fragment_offset;
    uint8_t ttl;
    uint8_t protocol;
    uint16_t header_checksum;
    Ipv4Addr src_ip;
    Ipv4Addr dst_ip;
} __attribute__((packed)) IpHeader;

_Static_assert(sizeof(IpHeader) == 20, "IpHeader size wrong");

#define IP_PROTO_ICMP 1
#define IP_PROTO_TCP 6
#define IP_PROTO_UDP 17

#define IP_FLAG_DF (1u << 14)
#define IP_FLAG_MF (1u << 13)
/** @brief Fragment offset bits of flags_fragment_offset, in 8-byte units. */
#define IP_FRAG_OFFSET_MASK 0x1FFFu

uint16_t InetChecksum(uint8_t *data, size_t len);

/* Incremental checksum helpers for summing non-contiguous regions (pseudo-header
   + L4 segment). Pass accum=0 to the first call, chain the result, then fold. */
uint32_t InetCsumPartial(const uint8_t *data, size_t len, uint32_t accum);
uint16_t InetCsumFold(uint32_t accum);
void IpRx(NetInterface *nif, uint8_t *data, uint16_t len, const uint8_t *src_mac);
int IpTx(uint8_t *payload, uint16_t payload_len, Ipv4Addr src_ip, Ipv4Addr dst_ip,
         uint8_t protocol);

/* Zero-copy send: prepend an IP header onto an already-built L4 frame and hand
   it to ARP/Ethernet. The builder must have reserved headroom for the Ethernet
   and IP headers (plus whatever L4 header it already prepended). */
int IpSend(TxFrame *f, Ipv4Addr src_ip, Ipv4Addr dst_ip, uint8_t protocol);

/**
 * @brief Sends a whole datagram bigger than the MTU as fragments.
 * @param dgram The datagram from its IP header; DF must be clear.
 * @param len Bytes in @p dgram.
 * @return ZUZU_OK, ERR_OVERFLOW if DF is set, or the routing or ring error that stopped it.
 */
int IpFragmentSend(const uint8_t *dgram, uint16_t len);

/** @brief Whether @p ip is the broadcast address of an attached interface's subnet. */
bool IpIsSubnetBroadcast(Ipv4Addr ip);

/**
 * @brief Rewrites the checksum for an edited 16-bit segment of the packet.
 * @param[out] csum The checksum to modify.
 * @param[in] old_v The old value.
 * @param[in] new_v The value to overwrite with.
 */
void CsumAdjust16(uint16_t *csum, uint16_t old_v, uint16_t new_v);

/**
 * @brief Rewrites the checksum for an edited 32-bit segment of the packet.
 * @param[out] csum The checksum to modify.
 * @param[in] old_v The old value.
 * @param[in] new_v The value to overwrite with.
 */
void CsumAdjust32(uint16_t *csum, uint32_t old_v, uint32_t new_v);

#endif /* IP_H */