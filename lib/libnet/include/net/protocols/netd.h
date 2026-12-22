/**
 * @file
 * @brief netd's service protocol: driver handshake, interface queries and interface config.
 */

#ifndef NETD_PROTOCOL_H
#define NETD_PROTOCOL_H

#ifdef __cplusplus
extern "C" {
#endif

#include <net/nettypes.h>
#include <net/protocols/nic.h>
#include <stdint.h>

/** @brief Kind of interface a driver provides; netd names interfaces after it. */
typedef enum {
    NETD_IFTYPE_ETH = 0, /**< Wired Ethernet: eth0, eth1, ... */
    NETD_IFTYPE_WLAN,    /**< Wi-Fi: wlan0, wlan1, ... */
    NETD_IFTYPE_PWIRE,   /**< Pseudo wire between two netd instances: pwire0, ... */
    NETD_IFTYPE_COUNT    /**< Number of types. */
} NetdIfType;

/** @brief One-byte opcodes on netd's service port. */
typedef enum {
    NETD_GET_NETIF = 1,       /**< Read the interface configuration (NetdNetif). */
    NETD_DRVHANDSHAKE_INIT,   /**< Driver begins: grants its doorbell and sends its MAC, a u64
                                 driver key (0 = derive it from the MAC) and a NetdIfType byte.
                                 The reply grants a port handle for the next two stages. */
    NETD_DRVHANDSHAKE_STAGE2, /**< Grants the tx ring's memory. Sent on the handle from INIT. */
    NETD_DRVHANDSHAKE_STAGE3, /**< Grants the rx ring's memory, on the handle from INIT; the reply
                                 holds the name and grants netd's event. */
    NETD_DRVNOTIFY,           /**< Reserved; unused. */
    NETD_DRVWATCH,            /**< Reserved; unused. */

    SOCKET_UDP,        /**< Reserved; sockets use the SOCK_* commands in net/socket.h. */
    SOCKET_UDP_RECV,   /**< Reserved. */
    SOCKET_UDP_SENDTO, /**< Reserved. */

    SOCKET_TCP,        /**< Reserved. */
    SOCKET_TCP_RECV,   /**< Reserved. */
    SOCKET_TCP_SEND,   /**< Reserved. */
    SOCKET_TCP_ACCEPT, /**< Reserved. */

    SOCKET_BIND,    /**< Reserved. */
    SOCKET_CONNECT, /**< Reserved. */
    SOCKET_LISTEN,  /**< Reserved. */
    SOCKET_CLOSE,   /**< Reserved. */

    SOCKET_IP,    /**< Reserved: raw IP sockets. */
    SOCKET_FRAME, /**< Reserved: raw Ethernet sockets. */

    NETD_SET_RXFILTER, /**< Replace the interface's receive filter (NetdRxFilter); the reply is an
                          Err. */
    NETD_IF_SET_ADDR,  /**< Set or clear an interface's address (NetdSetAddr); the reply is an Err. */
    NETD_IF_SET_FLAGS, /**< Set and clear interface flags (NetdSetFlags); the reply is an Err. */
    NETD_ROUTE_GET,    /**< Read one route table entry (NetdGetRoute); the reply is a NetdRoute or an
                          Err. */
    NETD_ROUTE_ADD,    /**< Add or replace a static route (NetdRouteReq); the reply is an Err. */
    NETD_ROUTE_DEL,    /**< Delete static routes to a network (NetdRouteReq); the reply is an Err. */
    NETD_NAT_GET,      /**< Read one NAT session (NetdGetNat); the reply is a NetdNatEntry or an Err. */
    NETD_NAT_STATS,    /**< Read the NAT counters; the reply is a NetdNatStats. */

    NETD_OPCODE_COUNT /**< Number of opcodes. */
} NetdOpcode;

/** @brief Interface flags, as NetdNetif.flags reports them and NETD_IF_SET_FLAGS changes them. */
typedef enum {
    NETD_IF_F_DHCP = 1u << 0,     /**< A DHCP client configures the address. */
    NETD_IF_F_FORWARD = 1u << 1,  /**< Packets for other hosts arriving here may be forwarded. */
    NETD_IF_F_NAT = 1u << 2,      /**< NAPT on traffic leaving here. */
    NETD_IF_F_LOOPBACK = 1u << 3, /**< The loopback interface; read-only. */
} NetdIfFlag;

/** @brief Flags NETD_IF_SET_FLAGS may change. */
#define NETD_IF_F_SETTABLE (NETD_IF_F_DHCP | NETD_IF_F_FORWARD | NETD_IF_F_NAT)

/** @brief Request carrying a bare NetdOpcode; currently unused. */
typedef struct {
    NetdOpcode op; /**< The opcode. */
} NetdHandshakeData;

/** @brief Request for NETD_GET_NETIF: the first attached interface at slot @c index or later. */
typedef struct {
    uint8_t op;    /**< NETD_GET_NETIF. */
    uint8_t index; /**< First slot to look at; 0 starts the walk. */
} NetdGetNetif;

/** @brief One network interface's configuration, as NETD_GET_NETIF returns it. */
typedef struct {
    uint32_t index;   /**< Slot this interface is in; ask for index + 1 to continue the walk. */
    Ipv4Addr ip;      /**< Interface address. */
    Ipv4Addr netmask; /**< Subnet mask. */
    Ipv4Addr gateway; /**< Default gateway. */
    Ipv4Addr dns;     /**< DNS server. */
    MacAddr mac;      /**< Hardware address. */
    char name[8];     /**< Interface name, NUL-terminated. */
    uint32_t link_up; /**< Nonzero while the driver reports link. */
    uint32_t stat[NIC_STAT_COUNT]; /**< Driver counters, indexed by NicStat; 0 with no driver. */
    uint32_t rx_flags;    /**< Receive filter flags (NIC_CNTL_*) the driver was last given. */
    uint32_t mcast_count; /**< Number of valid entries in mcast. */
    MacAddr mcast[NIC_MCAST_MAX]; /**< Multicast addresses the driver was last given. */
    uint32_t flags;      /**< NetdIfFlag bits. */
    uint32_t config_gen; /**< netd-wide counter, bumped on every address or flag change. */
} NetdNetif;

/** @brief Request for NETD_SET_RXFILTER: the whole receive filter, replacing the current one. */
typedef struct {
    uint8_t op;           /**< NETD_SET_RXFILTER. */
    uint8_t _pad[2];      /**< Zero, so the first word never reads as a SOCK_* command. */
    uint8_t index;        /**< Slot of the interface, as NetdNetif.index gives it. */
    uint32_t flags;       /**< NIC_CNTL_PROMISC and NIC_CNTL_ALLMULTI; other bits are ignored. */
    uint32_t mcast_count; /**< Number of entries in mcast, at most NIC_MCAST_MAX. */
    MacAddr mcast[NIC_MCAST_MAX]; /**< Multicast addresses to accept. */
} NetdRxFilter;

/** @brief Request for NETD_IF_SET_ADDR; refused with ERR_BUSY while NETD_IF_F_DHCP is set. */
typedef struct {
    uint8_t op;         /**< NETD_IF_SET_ADDR. */
    uint8_t _pad[2];    /**< Zero, so the first word never reads as a SOCK_* command. */
    uint8_t index;      /**< Slot of the interface, as NetdNetif.index gives it. */
    Ipv4Addr ip;        /**< New address; 0 clears it. */
    uint32_t prefix_len; /**< Subnet prefix length, 0 to 32. */
    Ipv4Addr gateway;   /**< Default gateway through this interface, or 0 for none. */
} NetdSetAddr;

/** @brief Request for NETD_IF_SET_FLAGS: bits in @c set are turned on, then bits in @c clear off. */
typedef struct {
    uint8_t op;      /**< NETD_IF_SET_FLAGS. */
    uint8_t _pad[2]; /**< Zero, so the first word never reads as a SOCK_* command. */
    uint8_t index;   /**< Slot of the interface, as NetdNetif.index gives it. */
    uint32_t set;    /**< NetdIfFlag bits to turn on; only NETD_IF_F_SETTABLE ones. */
    uint32_t clear;  /**< NetdIfFlag bits to turn off; only NETD_IF_F_SETTABLE ones. */
} NetdSetFlags;

/** @brief Who installed a route, as NetdRoute.origin reports it. */
typedef enum {
    NETD_ROUTE_CONNECTED = 0, /**< Subnet of an interface address. */
    NETD_ROUTE_DHCP,          /**< Learned from a DHCP lease. */
    NETD_ROUTE_STATIC,        /**< Added by configuration; the only kind ADD and DEL touch. */
    NETD_ROUTE_LOOPBACK,      /**< 127.0.0.0/8 via lo. */
} NetdRouteOrigin;

/** @brief Request for NETD_ROUTE_GET: the route at position @c index in lookup order. */
typedef struct {
    uint8_t op;      /**< NETD_ROUTE_GET. */
    uint8_t _pad[2]; /**< Zero, so the first word never reads as a SOCK_* command. */
    uint8_t index;   /**< Position in the table; ERR_NOENT past the end. */
} NetdGetRoute;

/** @brief One route, as NETD_ROUTE_GET returns it. */
typedef struct {
    Ipv4Addr dst;        /**< Destination network. */
    uint32_t prefix_len; /**< Prefix length, 0 to 32. */
    Ipv4Addr gateway;    /**< Next hop, or 0 when the network is on-link. */
    uint32_t ifindex;    /**< Interface slot, as NetdNetif.index gives it. */
    uint32_t metric;     /**< Preference among equal prefixes; lower wins. */
    uint32_t origin;     /**< NetdRouteOrigin. */
} NetdRoute;

/** @brief Request for NETD_ROUTE_ADD and NETD_ROUTE_DEL. */
typedef struct {
    uint8_t op;          /**< NETD_ROUTE_ADD or NETD_ROUTE_DEL. */
    uint8_t _pad[2];     /**< Zero, so the first word never reads as a SOCK_* command. */
    uint8_t ifindex;     /**< ADD: interface slot, as NetdNetif.index gives it. DEL: ignored. */
    Ipv4Addr dst;        /**< Destination network; host bits are ignored. */
    uint32_t prefix_len; /**< Prefix length, 0 to 32. */
    Ipv4Addr gateway;    /**< ADD: next hop on the interface's subnet, or 0 for on-link. */
    uint32_t metric;     /**< ADD: preference among equal prefixes; lower wins. */
} NetdRouteReq;

/** @brief Who created a NAT mapping, as NetdNatEntry.origin reports it. */
typedef enum {
    NETD_NAT_DYNAMIC = 0, /**< An outbound packet. */
    NETD_NAT_RULE,        /**< A port-forward rule. */
} NetdNatOrigin;

/** @brief NAT session state, as NetdNatEntry.state reports it. */
typedef enum {
    NETD_NAT_NEW = 0,     /**< Opened; UDP and ICMP stay here. */
    NETD_NAT_ESTABLISHED, /**< TCP SYN+ACK came back. */
    NETD_NAT_CLOSING,     /**< TCP FIN both ways, or a RST. */
} NetdNatState;

/** @brief Request for NETD_NAT_GET: the first session at slot @c index or later. */
typedef struct {
    uint8_t op;      /**< NETD_NAT_GET. */
    uint8_t _pad[3]; /**< Zero, so the first word never reads as a SOCK_* command. */
    uint32_t index;  /**< First slot to look at; 0 starts the walk. */
} NetdGetNat;

/** @brief One NAT session and its mapping, as NETD_NAT_GET returns it. */
typedef struct {
    uint32_t index;      /**< Slot this session is in; ask for index + 1 to continue the walk. */
    uint8_t proto;       /**< IP protocol number. */
    uint8_t origin;      /**< NetdNatOrigin of the mapping. */
    uint8_t state;       /**< NetdNatState. */
    uint8_t _pad;        /**< Zero. */
    Ipv4Addr lan_ip;     /**< Inside host. */
    uint16_t lan_port;   /**< Inside port or ICMP identifier, host order. */
    uint16_t ext_port;   /**< Port or identifier on the NAT address, host order. */
    Ipv4Addr rem_ip;     /**< Remote host. */
    uint16_t rem_port;   /**< Remote port the session was opened to, host order; 0 for ICMP. */
    uint16_t _pad2;      /**< Zero. */
    uint32_t expires_ms; /**< Time left before the session expires. */
} NetdNatEntry;

/** @brief NAT counters, as NETD_NAT_STATS returns them. */
typedef struct {
    uint32_t out;      /**< Packets translated outbound. */
    uint32_t in;       /**< Packets translated inbound. */
    uint32_t filtered; /**< Inbound packets the restricted-cone filter dropped. */
    uint32_t no_port;  /**< Flows dropped because every NAT port was taken. */
    uint32_t full;     /**< Flows dropped because no session could be evicted. */
    uint32_t sessions; /**< Sessions in use. */
    uint32_t mappings; /**< Mappings in use. */
} NetdNatStats;

#ifdef __cplusplus
}
#endif

#endif // NETD_PROTOCOL_H