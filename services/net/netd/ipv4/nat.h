#ifndef NETD_IPV4_NAT_H
#define NETD_IPV4_NAT_H

#include "netif/netif.h"
#include <net/protocols/netd.h>
#include <stdbool.h>
#include <stdint.h>

#define NAT_MAPPINGS 1024
#define NAT_SESSIONS 1024
#define NAT_NONE 0xFFFFu
#define NAT_PORT_MIN 20000u
#define NAT_PORT_MAX 49151u

#define NAT_FIN_OUT 1
#define NAT_FIN_IN 2

/** @brief Where a mapping came from. */
typedef enum {
    NAT_DYNAMIC, /**< Created by an outbound packet. */
    NAT_RULE,    /**< Created by a port-forwarding rule. */
} NatOrigin;

/** @brief Session state; Step 6 adds the TCP states. */
typedef enum {
    NAT_SESS_NEW,         /**< SYN seen; UDP and ICMP stay here. */
    NAT_SESS_ESTABLISHED, /**< SYN+ACK came back. */
    NAT_SESS_CLOSING,     /**< FIN both ways, or a RST. */
} NatSessState;

typedef struct {                 /* one per (proto, lan_ip, lan_port) */
    uint8_t used, proto, origin; /* origin: NAT_DYNAMIC or NAT_RULE */
    Ipv4Addr lan_ip;
    NetPort lan_port;
    NetPort ext_port;
    uint16_t sessions;
    uint16_t next_lan, next_ext; /* hash chains */
} NatMapping;

typedef struct { /* one per remote a mapping talks to */
    uint8_t used, state;
    uint16_t mapping;
    Ipv4Addr rem_ip;
    NetPort rem_port;
    uint32_t expire_ms;
    uint16_t next; /* hash chain */
    uint8_t fin;
} NatSession;

/** @brief Empties the NAT tables. */
void NatInit(void);

/**
 * @brief Rewrites an outbound packet's source address and port to @p out's address and a mapped
 * port.
 * @param out Interface the packet leaves through; its address becomes the new source.
 * @param pkt IPv4 packet, starting at its IP header, already copied into the TX frame.
 * @param len Total length of @p pkt in bytes.
 * @return true to send the packet, false to drop it.
 */
bool NatOutbound(const NetInterface *out, uint8_t *pkt, uint16_t len);

/**
 * @brief This represents the fate of the packet after routing rules are applied.
 */
typedef enum {
    NAT_LOCAL,   /**< This packet will go into the system. */
    NAT_FORWARD, /**< This packet will be forwarded. */
    NAT_DROP     /**< This packet will be dropped. */
} NatVerdict;

/**
 * @brief Applies decision rules to an inbound packet.
 *
 * @param[in] pkt The packet to decide on.
 * @param[in] len The length of the packet.
 *
 * @return The final verdict.
 */
NatVerdict NatInbound(uint8_t *pkt, uint16_t len);

/**
 * @brief Describes the first session in use at slot @p from or later.
 * @param from First session slot to look at.
 * @param out Filled with the session and its mapping.
 * @return true if one was found, false past the last session.
 */
bool NatEntryAt(uint32_t from, NetdNatEntry *out);

/**
 * @brief Reads the NAT counters and table occupancy.
 * @param out Filled with the counters.
 */
void NatStatsGet(NetdNatStats *out);

#endif
