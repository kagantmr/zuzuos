
#ifndef ICMP_H
#define ICMP_H

#include "../common/globals.h"
#include <zuzu/types.h>

typedef struct __attribute__((packed)) {
    uint8_t type;
    uint8_t code;
    uint16_t checksum;
    uint16_t identifier;
    uint16_t sequence;
} IcmpHdr;

void IcmpRx(uint8_t *payload, size_t payload_len, Ipv4Addr src_ip);

/**
* @brief Sends an ICMP error about @p orig back to its sender.
*/
void IcmpSendError(uint8_t type, uint8_t code, uint16_t mtu, const uint8_t *orig, uint16_t orig_len);

#define ICMP_ECHO_REPLY 0
#define ICMP_ECHO_REQUEST 8

#define ICMP_DEST_UNREACH 3
#define ICMP_DEST_UNREACH_NET 0
#define ICMP_DEST_UNREACH_PROTO 2
#define ICMP_DEST_UNREACH_PORT 3
#define ICMP_DEST_UNREACH_FRAG 4

#define ICMP_TIME_EXCEEDED 11
#define ICMP_TIME_EXCEEDED_REASM 1

_Static_assert(sizeof(IcmpHdr) == 8, "ICMP header is not sized correctly");

#endif /* ICMP_H */
