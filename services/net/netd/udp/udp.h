#ifndef UDP_H
#define UDP_H

#include "base/globals.h"
#include "netif/netif.h"
#include <zuzu/types.h>

typedef struct __attribute__((packed)) {
    NetPort src_port;
    NetPort dst_port;
    uint16_t length; // UDP header + data
    uint16_t checksum;
} UdpHeader;

_Static_assert(sizeof(UdpHeader) == 8, "UdpHdr size");

#define UDP_MAX_TABLE 64
#define UDP_MAX_PAYLOAD (NIC_MTU - 20 - 8) // 1472
/** @brief Largest UDP payload with fragmentation: 65535 minus the IP and UDP headers. */
#define UDP_MAX_DGRAM 65507u

typedef void (*UdpCallback)(NetInterface *in, Ipv4Addr src_ip, NetPort src_port, NetPort dst_port,
                            const uint8_t *data, uint16_t len);
void UdpInit(void);
int UdpBind(NetPort port, UdpCallback handler);
void UdpUnbind(NetPort port);
/** @brief Delivers a UDP datagram to its port's handler; false if no handler is bound. */
bool UdpRecv(NetInterface *in, void *data, uint16_t len, Ipv4Addr src_ip, Ipv4Addr dst_ip);
int UdpSend(Ipv4Addr dst_ip, NetPort src_port, NetPort dst_port, const uint8_t *payload,
            uint16_t payload_len);
/** @brief UdpSend with @p src_ip as the source address, or the route's choice when it is 0. */
int UdpSendFrom(Ipv4Addr src_ip, Ipv4Addr dst_ip, NetPort src_port, NetPort dst_port,
                const uint8_t *payload, uint16_t payload_len);
/* UdpSend out of nif, with nif's address as the source. */
int UdpSendVia(NetInterface *nif, Ipv4Addr dst_ip, NetPort src_port, NetPort dst_port,
               const uint8_t *payload, uint16_t payload_len);

#endif