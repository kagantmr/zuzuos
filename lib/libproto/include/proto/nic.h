/**
 * @file
 * @brief netd protocol for network drivers.
 *
 * The driver opens a session (proto/session.h) with a NicShm and both doorbells, and names its
 * hardware with SESSION_START. After that the two only talk through the shared memory: the side
 * that changes it rings the other.
 */

#ifndef PROTO_NIC_H
#define PROTO_NIC_H

#include <proto/session.h>

/** @brief Ending added to a netd's service name to get the one for its drivers. */
#define NIC_SERVICE_SUFFIX ".nic"

/** @brief Length of a MAC address in bytes. */
#define NIC_MAC_LEN 6
/** @brief Size of an interface name, with its NUL. */
#define NIC_NAME_MAX 8

/** @brief Kind of interface a driver provides; netd names interfaces after it. */
typedef enum {
    NIC_TYPE_ETH = 0, /**< Wired Ethernet: eth0, eth1, ... */
    NIC_TYPE_WLAN,    /**< Wi-Fi: wlan0, wlan1, ... */
    NIC_TYPE_PWIRE,   /**< Pseudo wire between two netd instances: pwire0, ... */
    NIC_TYPE_COUNT    /**< Number of types. */
} NicType;

/** @brief SESSION_START request. */
typedef struct {
    uint32_t op;              /**< SESSION_START. */
    uint32_t type;            /**< A NicType. */
    uint64_t key;             /**< Tells the hardware apart, so a restarted driver gets its
                                   interface back; 0 uses the MAC address. */
    uint8_t mac[NIC_MAC_LEN]; /**< Hardware address. */
    uint8_t link_down;        /**< Non-zero if there is no link yet; netd copies it to NicStats. */
    uint8_t _pad;             /**< Zero. */
} NicStartRequest;
PROTO_REQUEST(NicStartRequest);

/** @brief SESSION_START reply. */
typedef struct {
    Err status;              /**< ZUZU_OK, or an error code. */
    char name[NIC_NAME_MAX]; /**< Name of the interface, NUL-terminated. */
} NicStartReply;
PROTO_REPLY(NicStartReply);

/** @brief Bytes per frame slot. */
#define NIC_FRAME_SIZE 1536
/** @brief Slots per ring, a power of two; one stays empty. */
#define NIC_RING_DEPTH 128
/** @brief Largest IP packet in a frame. */
#define NIC_MTU 1500

/** @brief One frame slot. */
typedef struct {
    uint32_t len;                 /**< Bytes of @c data in use. */
    uint8_t data[NIC_FRAME_SIZE]; /**< Frame bytes. */
} NicFrame;

/** @brief A ring of frames; empty when head == tail. */
typedef struct {
    NicFrame slots[NIC_RING_DEPTH]; /**< Frame slots. */
    volatile uint32_t head;         /**< Next slot the producer writes. */
    volatile uint32_t tail;         /**< Next slot the consumer reads. */
} NicRing;

/** @brief Driver statistics counters. */
typedef enum {
    NIC_STAT_IRQ = 0,         /**< Interrupts serviced. */
    NIC_STAT_RX_PACKETS,      /**< Frames delivered to the rx ring. */
    NIC_STAT_TX_PACKETS,      /**< Frames the hardware finished sending. */
    NIC_STAT_RX_RING_FULL,    /**< Frames dropped because the rx ring was full. */
    NIC_STAT_RX_ERRORS,       /**< Received frames the NIC flagged as bad. */
    NIC_STAT_RX_OVERSIZE,     /**< Received frames dropped for exceeding NIC_FRAME_SIZE. */
    NIC_STAT_TX_DROPS,        /**< Frames dropped because the tx FIFO was full. */
    NIC_STAT_TX_TIMEOUTS,     /**< Times the driver found its tx ring stuck. */
    NIC_STAT_RX_OVERFLOWS,    /**< Times the NIC's rx buffer overflowed. */
    NIC_STAT_TX_UNDERRUNS,    /**< Times the NIC's tx buffer ran dry mid-frame. */
    NIC_STAT_IRQ_OTHER,       /**< Interrupts with a cause the driver does not handle. */
    NIC_STAT_MAC_RX_BYTES,    /**< Bytes the MAC received, from its MIB; wraps at 2^32. */
    NIC_STAT_MAC_TX_BYTES,    /**< Bytes the MAC sent, from its MIB; wraps at 2^32. */
    NIC_STAT_MAC_RX_FCS,      /**< Frames the MAC received with a bad FCS. */
    NIC_STAT_MAC_RX_ALIGN,    /**< Frames the MAC received with an alignment error. */
    NIC_STAT_MAC_RX_RUNT,     /**< Runt frames the MAC received. */
    NIC_STAT_MAC_RX_OVERSIZE, /**< Oversize frames the MAC received. */
    NIC_STAT_COUNT            /**< Number of counters. */
} NicStat;

/** @brief What the driver reports, for netd and tools to read. */
typedef struct {
    volatile uint32_t stat[NIC_STAT_COUNT]; /**< Counters, indexed by NicStat. */
    volatile uint32_t link_down;            /**< Non-zero while there is no link. */
} NicStats;

/** @brief Most multicast addresses in a filter. */
#define NIC_MCAST_MAX 15
/** @brief NicFilter::flags: receive everything. */
#define NIC_FILTER_PROMISC (1u << 0)
/** @brief NicFilter::flags: receive all multicast frames. */
#define NIC_FILTER_ALLMULTI (1u << 1)

/** @brief Which frames an interface receives besides broadcasts and its own. */
typedef struct {
    uint32_t flags;                            /**< NIC_FILTER_* bits. */
    uint32_t mcast_count;                      /**< Entries used in @c mcast. */
    uint8_t mcast[NIC_MCAST_MAX][NIC_MAC_LEN]; /**< Multicast addresses to accept. */
} NicFilter;

/** @brief Memory a driver shares with netd. */
typedef struct {
    NicRing rx;                   /**< Frames received; the driver produces. */
    NicRing tx;                   /**< Frames to send; netd produces. */
    NicStats stats;               /**< Written by the driver. */
    volatile NicFilter filter;    /**< Written by netd. */
    volatile uint32_t filter_seq; /**< Written by netd after @c filter: counts changes. */
} NicShm;

/** @brief Size of the shared memory: NicShm rounded up to whole pages. */
#define NIC_SHM_BYTES ((sizeof(NicShm) + 4095u) & ~(size_t)4095u)

#endif /* PROTO_NIC_H */
