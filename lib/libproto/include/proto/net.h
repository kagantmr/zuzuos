/**
 * @file
 * @brief netd protocol for interfaces, routes and NAT.
 *
 * None of these ops needs a session. Addresses are in network byte order.
 */

#ifndef PROTO_NET_H
#define PROTO_NET_H

#include <proto/nic.h>

/** @brief Name of the main netd; others run under names of their own. */
#define NET_SERVICE "/svc/netd"

/** @brief Read an interface. NetIndexRequest -> NetIfReply. */
#define NET_IF_GET PROTO_OP(PROTO_NET, 1)
/** @brief Set or clear an interface's address. NetIfAddrRequest -> ProtoReply. */
#define NET_IF_SET_ADDR PROTO_OP(PROTO_NET, 2)
/** @brief Change interface flags. NetIfFlagsRequest -> ProtoReply. */
#define NET_IF_SET_FLAGS PROTO_OP(PROTO_NET, 3)
/** @brief Replace an interface's receive filter. NetIfFilterRequest -> ProtoReply. */
#define NET_IF_SET_FILTER PROTO_OP(PROTO_NET, 4)
/** @brief Read a route. NetIndexRequest -> NetRouteReply. */
#define NET_ROUTE_GET PROTO_OP(PROTO_NET, 5)
/** @brief Add or replace a static route. NetRouteRequest -> ProtoReply. */
#define NET_ROUTE_ADD PROTO_OP(PROTO_NET, 6)
/** @brief Delete the static routes to a network. NetRouteRequest -> ProtoReply. */
#define NET_ROUTE_DEL PROTO_OP(PROTO_NET, 7)
/** @brief Read a NAT session. NetIndexRequest -> NetNatReply. */
#define NET_NAT_GET PROTO_OP(PROTO_NET, 8)
/** @brief Read the NAT counters. ProtoRequest -> NetNatStatsReply. */
#define NET_NAT_STATS PROTO_OP(PROTO_NET, 9)

/**
 * @brief Request for one entry of a table.
 *
 * Interfaces and NAT sessions leave gaps: the reply is the first one at @c index or later. The
 * next one is asked for with the returned index plus one. Past the end the status is ERR_NOENT.
 */
typedef struct {
    uint32_t op;    /**< NET_IF_GET, NET_ROUTE_GET or NET_NAT_GET. */
    uint32_t index; /**< Position in the table; 0 starts the walk. */
} NetIndexRequest;
PROTO_REQUEST(NetIndexRequest);

/** @brief Interface flags. */
typedef enum {
    NET_IF_F_DHCP = 1u << 0,     /**< A DHCP client configures the address. */
    NET_IF_F_FORWARD = 1u << 1,  /**< Packets for other hosts arriving here may be forwarded. */
    NET_IF_F_NAT = 1u << 2,      /**< NAPT on traffic leaving here; only its replies get in. */
    NET_IF_F_LOOPBACK = 1u << 3, /**< The loopback interface; read-only. */
} NetIfFlag;

/** @brief Flags NET_IF_SET_FLAGS may change. */
#define NET_IF_F_SETTABLE (NET_IF_F_DHCP | NET_IF_F_FORWARD | NET_IF_F_NAT)

/** @brief One network interface. */
typedef struct {
    uint32_t index;                /**< Its slot; the other ops take it. */
    uint32_t ip;                   /**< Address, or 0. */
    uint32_t netmask;              /**< Subnet mask. */
    uint32_t gateway;              /**< Default gateway, or 0. */
    uint32_t dns;                  /**< DNS server, or 0. */
    uint8_t mac[NIC_MAC_LEN];      /**< Hardware address. */
    char name[NIC_NAME_MAX];       /**< Name, NUL-terminated. */
    uint32_t link_up;              /**< Non-zero while there is a link. */
    uint32_t stat[NIC_STAT_COUNT]; /**< Driver counters, indexed by NicStat. */
    NicFilter filter;              /**< Receive filter. */
    uint32_t flags;                /**< NetIfFlag bits. */
    uint32_t config_gen;           /**< Counts address, flag and route changes in all of netd. */
} NetIf;

/** @brief NET_IF_GET reply. */
typedef struct {
    Err status; /**< ZUZU_OK, or an error code. */
    NetIf nif;  /**< The interface. */
} NetIfReply;
PROTO_REPLY(NetIfReply);

/** @brief NET_IF_SET_ADDR request; refused with ERR_BUSY while NET_IF_F_DHCP is set. */
typedef struct {
    uint32_t op;         /**< NET_IF_SET_ADDR. */
    uint32_t index;      /**< Interface. */
    uint32_t ip;         /**< New address; 0 clears it. */
    uint32_t prefix_len; /**< Subnet prefix length, 0 to 32. */
    uint32_t gateway;    /**< Default gateway through this interface, or 0 for none. */
} NetIfAddrRequest;
PROTO_REQUEST(NetIfAddrRequest);

/** @brief NET_IF_SET_FLAGS request: @c set is turned on, then @c clear off. */
typedef struct {
    uint32_t op;    /**< NET_IF_SET_FLAGS. */
    uint32_t index; /**< Interface. */
    uint32_t set;   /**< NET_IF_F_SETTABLE bits to turn on. */
    uint32_t clear; /**< NET_IF_F_SETTABLE bits to turn off. */
} NetIfFlagsRequest;
PROTO_REQUEST(NetIfFlagsRequest);

/** @brief NET_IF_SET_FILTER request. */
typedef struct {
    uint32_t op;      /**< NET_IF_SET_FILTER. */
    uint32_t index;   /**< Interface. */
    NicFilter filter; /**< The whole new filter. */
} NetIfFilterRequest;
PROTO_REQUEST(NetIfFilterRequest);

/** @brief Who installed a route. */
typedef enum {
    NET_ROUTE_CONNECTED = 0, /**< Subnet of an interface address. */
    NET_ROUTE_DHCP,          /**< Learned from a DHCP lease. */
    NET_ROUTE_STATIC,        /**< Added by configuration; the only kind ADD and DEL touch. */
    NET_ROUTE_LOOPBACK,      /**< 127.0.0.0/8 via lo. */
} NetRouteOrigin;

/** @brief One route. */
typedef struct {
    uint32_t dst;        /**< Destination network; host bits are ignored. */
    uint32_t prefix_len; /**< Prefix length, 0 to 32. */
    uint32_t gateway;    /**< Next hop, or 0 when the network is on-link. */
    uint32_t ifindex;    /**< Interface; DEL ignores it. */
    uint32_t metric;     /**< Preference among equal prefixes; lower wins. */
    uint32_t origin;     /**< NetRouteOrigin; ADD and DEL ignore it. */
} NetRoute;

/** @brief NET_ROUTE_GET reply; routes come in lookup order. */
typedef struct {
    Err status;     /**< ZUZU_OK, or an error code. */
    NetRoute route; /**< The route. */
} NetRouteReply;
PROTO_REPLY(NetRouteReply);

/** @brief NET_ROUTE_ADD and NET_ROUTE_DEL request. */
typedef struct {
    uint32_t op;    /**< NET_ROUTE_ADD or NET_ROUTE_DEL. */
    NetRoute route; /**< The route. */
} NetRouteRequest;
PROTO_REQUEST(NetRouteRequest);

/** @brief Who created a NAT mapping. */
typedef enum {
    NET_NAT_DYNAMIC = 0, /**< An outbound packet. */
    NET_NAT_RULE,        /**< A port-forward rule. */
} NetNatOrigin;

/** @brief State of a NAT session. */
typedef enum {
    NET_NAT_NEW = 0,     /**< Opened; UDP and ICMP stay here. */
    NET_NAT_ESTABLISHED, /**< TCP SYN+ACK came back. */
    NET_NAT_CLOSING,     /**< TCP FIN both ways, or a RST. */
} NetNatState;

/** @brief One NAT session and its mapping. Ports are in host byte order. */
typedef struct {
    uint32_t index;      /**< Its slot. */
    uint8_t proto;       /**< IP protocol number. */
    uint8_t origin;      /**< NetNatOrigin of the mapping. */
    uint8_t state;       /**< NetNatState. */
    uint8_t _pad;        /**< Zero. */
    uint32_t lan_ip;     /**< Inside host. */
    uint16_t lan_port;   /**< Inside port or ICMP identifier. */
    uint16_t ext_port;   /**< Port or identifier on the NAT address. */
    uint32_t rem_ip;     /**< Remote host. */
    uint16_t rem_port;   /**< Remote port the session was opened to; 0 for ICMP. */
    uint16_t _pad2;      /**< Zero. */
    uint32_t expires_ms; /**< Time left before the session expires. */
} NetNatEntry;

/** @brief NET_NAT_GET reply. */
typedef struct {
    Err status;        /**< ZUZU_OK, or an error code. */
    NetNatEntry entry; /**< The session. */
} NetNatReply;
PROTO_REPLY(NetNatReply);

/** @brief NAT counters. */
typedef struct {
    uint32_t out;      /**< Packets translated outbound. */
    uint32_t in;       /**< Packets translated inbound. */
    uint32_t filtered; /**< Inbound packets the restricted-cone filter dropped. */
    uint32_t no_port;  /**< Flows dropped because every NAT port was taken. */
    uint32_t full;     /**< Flows dropped because no session could be evicted. */
    uint32_t sessions; /**< Sessions in use. */
    uint32_t mappings; /**< Mappings in use. */
} NetNatStats;

/** @brief NET_NAT_STATS reply. */
typedef struct {
    Err status;        /**< ZUZU_OK, or an error code. */
    NetNatStats stats; /**< The counters. */
} NetNatStatsReply;
PROTO_REPLY(NetNatStatsReply);

#endif /* PROTO_NET_H */
