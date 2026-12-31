/**
 * @file netif.h
 *
 * @brief Network interfaces: one per attached NIC driver.
 */

#ifndef NETD_NETIF_H
#define NETD_NETIF_H

#include "base/globals.h"
#include <convert.h>
#include <msg/session.h>
#include <net/packetring.h>
#include <proto/net.h>
#include <proto/nic.h>

/** @brief Number of interface slots. */
#define NETIF_MAX 4
/** @brief Size of Netif.name, matching NetIf.name. */
#define NETIF_NAME_MAX NIC_NAME_MAX

/** @brief An interface's link to its driver. */
typedef struct {
    Session *session; /**< The driver's session, or NULL while there is no driver. */
    NicRing *tx_ring; /**< Frames netd produces for the driver, or NULL without one. */
    NicRing *rx_ring; /**< Frames the driver produces for netd, or NULL without one. */
    NicStats *stats;  /**< Driver counters and link state; never NULL. */
} NetifDriver;

/** @brief One network interface. */
typedef struct {
    char name[NETIF_NAME_MAX]; /**< Interface name, e.g. "eth0". */
    uint8_t index;             /**< Slot in netifs[]. */
    MacAddr mac;               /**< Hardware address reported by the driver. */
    Ipv4Addr ip;               /**< IPv4 address, 0 until configured. */
    Ipv4Addr netmask;          /**< Subnet mask of ip. */
    Ipv4Addr dns;              /**< Resolver learned on this interface. */
    bool link_up;              /**< Link state last seen in drv.stats. */
    bool known;                /**< A driver has attached to this slot since netd started. */
    uint32_t flags;            /**< NetIfFlag bits. */
    NicFilter filter;          /**< Receive filter for the driver. */
    NetifDriver drv;           /**< Driver link. */
} NetInterface;

/** @brief Interface table. */
extern NetInterface netifs[NETIF_MAX];

/** @brief Loopback interface: owns 127.0.0.0/8 and carries traffic to netd's own addresses. */
extern NetInterface netif_lo;

/** @brief Prepares every slot of netifs[]; call once at startup. */
void NetifInit(void);

/** @brief Interface of the default route, else the first attached one. */
NetInterface *NetifDefault(void);

/** @brief The interface single-interface code uses until routing picks one per packet. */
#define netif (*NetifDefault())

/** @brief Whether slot @p n holds an interface; it stays, without a link, if its driver dies. */
static inline bool NetifAttached(const NetInterface *n) { return n->known; }

/** @brief Connects @p n to the driver behind @p s, whose shared memory is mapped. */
void NetifSetDriver(NetInterface *n, Session *s);

/** @brief Disconnects @p n from its driver; the link goes down. */
void NetifDropDriver(NetInterface *n);

/** @brief Hands @p n's receive filter to its driver, if there is one. */
void NetifSendFilter(NetInterface *n);

/** @brief Directed broadcast address of @p n's subnet. */
static inline Ipv4Addr NetifBroadcast(const NetInterface *n) { return n->ip | ~n->netmask; }

/** @brief Whether @p ip is on @p n's subnet. */
static inline bool NetifOnLink(const NetInterface *n, Ipv4Addr ip)
{
    return ((ip ^ n->ip) & n->netmask) == 0;
}

/** @brief Whether @p ip is in 127.0.0.0/8. */
static inline bool Ipv4IsLoopback(Ipv4Addr ip) { return (ntohl(ip) >> 24) == 127; }

/** @brief Source address for a packet to @p dst sent through @p n. */
static inline Ipv4Addr NetifSource(const NetInterface *n, Ipv4Addr dst)
{
    return n == &netif_lo ? dst : n->ip;
}

/** @brief Whether @p ip is in 224.0.0.0/4. */
static inline bool Ipv4IsMulticast(Ipv4Addr ip) { return (ntohl(ip) >> 28) == 0xE; }

/** @brief Interface to send to @p dst on: lo for local addresses, else the one the route table
 * picks. */
NetInterface *NetifRoute(Ipv4Addr dst);

/** @brief The attached interface that owns address @p ip, or NULL. */
NetInterface *NetifByIp(Ipv4Addr ip);

#endif /* NETD_NETIF_H */
