/**
 * @file
 * @brief netd protocol for TCP and UDP sockets.
 *
 * A program opens one session (proto/session.h) with both doorbells and no shared memory. Each
 * socket then brings memory of its own: a SockShm and one ring per direction. Data never goes
 * through messages: the side that moves a ring rings the other. Addresses are in network byte
 * order, ports in host byte order.
 */

#ifndef PROTO_SOCKET_H
#define PROTO_SOCKET_H

#include <proto/session.h>
#include <zuzu/shm_ring.h>

/**
 * @brief Open a socket. SockOpenRequest -> SockOpenReply; comes with its memory, SOCK_MEM_BYTES
 * long.
 */
#define SOCK_OPEN PROTO_OP(PROTO_SOCKET, 1)
/** @brief Bind a UDP socket to a local port. SockBindRequest -> ProtoReply. */
#define SOCK_BIND PROTO_OP(PROTO_SOCKET, 2)
/** @brief Accept TCP connections on a port. SockListenRequest -> ProtoReply. */
#define SOCK_LISTEN PROTO_OP(PROTO_SOCKET, 3)
/** @brief Start a TCP connection; SockShm::state tells how it goes. SockConnectRequest ->
 * ProtoReply. */
#define SOCK_CONNECT PROTO_OP(PROTO_SOCKET, 4)
/**
 * @brief Take a waiting connection. SockRequest -> SockOpenReply, or ERR_BUFEMPTY if there is
 * none; comes with the new socket's memory.
 */
#define SOCK_ACCEPT PROTO_OP(PROTO_SOCKET, 5)
/** @brief Set an option of a UDP socket. SockOptRequest -> ProtoReply. */
#define SOCK_SETOPT PROTO_OP(PROTO_SOCKET, 6)
/** @brief Close a socket. SockRequest -> ProtoReply. */
#define SOCK_CLOSE PROTO_OP(PROTO_SOCKET, 7)

/** @brief Socket kind. */
typedef enum {
    SOCK_KIND_TCP = 1, /**< Stream socket. */
    SOCK_KIND_UDP = 2  /**< Datagram socket. */
} SockType;

/** @brief Socket options. */
typedef enum {
    SOCK_OPT_IF_WEAK = 1,   /**< Weak interface affinity: value is an interface index or
                                 SOCK_IFINDEX_ANY. Receives from every interface; broadcasts leave
                                 through this one; unicast is routed but carries this interface's
                                 address. */
    SOCK_OPT_IF_STRONG = 2, /**< Strong interface affinity: value is an interface index or
                                 SOCK_IFINDEX_ANY. Receives only what arrives on this interface and
                                 sends everything out of it. */
    SOCK_OPT_BROADCAST = 3, /**< Non-zero allows sending to a broadcast address. */
} SockOpt;

/** @brief Value for SOCK_OPT_IF_WEAK and SOCK_OPT_IF_STRONG that clears the affinity. */
#define SOCK_IFINDEX_ANY 0xFFFFFFFFu

/** @brief SOCK_OPEN request. */
typedef struct {
    uint32_t op;   /**< SOCK_OPEN. */
    uint32_t kind; /**< A SockType. */
} SockOpenRequest;
PROTO_REQUEST(SockOpenRequest);

/** @brief SOCK_OPEN and SOCK_ACCEPT reply. */
typedef struct {
    Err status;    /**< ZUZU_OK, or an error code. */
    uint32_t sock; /**< netd's number for the socket. */
} SockOpenReply;
PROTO_REPLY(SockOpenReply);

/** @brief Request that only names a socket. */
typedef struct {
    uint32_t op;   /**< SOCK_ACCEPT or SOCK_CLOSE. */
    uint32_t sock; /**< Socket. */
} SockRequest;
PROTO_REQUEST(SockRequest);

/** @brief SOCK_BIND request. */
typedef struct {
    uint32_t op;     /**< SOCK_BIND. */
    uint32_t sock;   /**< Socket. */
    uint16_t port;   /**< Local port, or 0 for any free one. */
    uint8_t _pad[2]; /**< Zero. */
} SockBindRequest;
PROTO_REQUEST(SockBindRequest);

/** @brief SOCK_LISTEN request. */
typedef struct {
    uint32_t op;      /**< SOCK_LISTEN. */
    uint32_t sock;    /**< Socket. */
    uint16_t port;    /**< Local port. */
    uint8_t _pad[2];  /**< Zero. */
    uint32_t backlog; /**< Connections to queue before refusing more. */
} SockListenRequest;
PROTO_REQUEST(SockListenRequest);

/** @brief SOCK_CONNECT request. */
typedef struct {
    uint32_t op;     /**< SOCK_CONNECT. */
    uint32_t sock;   /**< Socket. */
    uint32_t ip;     /**< Peer address. */
    uint16_t port;   /**< Peer port. */
    uint8_t _pad[2]; /**< Zero. */
} SockConnectRequest;
PROTO_REQUEST(SockConnectRequest);

/** @brief SOCK_SETOPT request. */
typedef struct {
    uint32_t op;    /**< SOCK_SETOPT. */
    uint32_t sock;  /**< Socket. */
    uint32_t opt;   /**< A SockOpt. */
    uint32_t value; /**< Its value. */
} SockOptRequest;
PROTO_REQUEST(SockOptRequest);

/** @brief Socket state. */
typedef enum {
    SOCK_STATE_OPEN = 0,    /**< Created, not bound or connected. */
    SOCK_STATE_BOUND,       /**< Bound to a local port. */
    SOCK_STATE_LISTENING,   /**< Accepting connections. */
    SOCK_STATE_CONNECTING,  /**< Connect in progress. */
    SOCK_STATE_ESTABLISHED, /**< Connected. */
    SOCK_STATE_CLOSED,      /**< Finished; SockShm::error says why, ZUZU_OK for an orderly end. */
} SockState;

/** @brief SockShm::flags: the peer closed; the rx ring holds the last bytes. */
#define SOCK_F_EOF (1u << 0)

/** @brief Header at the start of a socket's memory. */
typedef struct {
    ShmRingHdr tx;                    /**< Written by the program, read by netd. */
    ShmRingHdr rx;                    /**< Written by netd, read by the program. */
    volatile uint32_t state;          /**< A SockState. */
    volatile int32_t error;           /**< Why the socket closed. */
    volatile uint32_t flags;          /**< SOCK_F_* bits. */
    volatile uint32_t rx_dropped;     /**< UDP datagrams dropped on a full rx ring. */
    volatile uint32_t accept_pending; /**< Connections waiting on a listener. */
    uint32_t local_ip;                /**< Local address. */
    uint32_t remote_ip;               /**< Peer address, once connected. */
    uint16_t local_port;              /**< Local port. */
    uint16_t remote_port;             /**< Peer port, once connected. */
} SockShm;

/** @brief Bytes in each ring; a power of two. */
#define SOCK_RING_SIZE 65536u
/** @brief Bytes reserved for SockShm before the rings. */
#define SOCK_HDR_BYTES 256u
/** @brief Size of a socket's memory: header, tx ring, rx ring. */
#define SOCK_MEM_BYTES (SOCK_HDR_BYTES + (2u * SOCK_RING_SIZE))

PROTO_ASSERT(sizeof(SockShm) <= SOCK_HDR_BYTES, "SockShm must fit its header area");
PROTO_ASSERT((SOCK_RING_SIZE & (SOCK_RING_SIZE - 1)) == 0, "SOCK_RING_SIZE must be a power of two");

/**
 * @brief Data area of a socket's tx ring.
 *
 * @param[in] s Socket header.
 * @return The first byte of the tx ring.
 */
static inline uint8_t *GetSocketTxData(SockShm *s) { return (uint8_t *)s + SOCK_HDR_BYTES; }

/**
 * @brief Data area of a socket's rx ring.
 *
 * @param[in] s Socket header.
 * @return The first byte of the rx ring.
 */
static inline uint8_t *GetSocketRxData(SockShm *s)
{
    return (uint8_t *)s + SOCK_HDR_BYTES + SOCK_RING_SIZE;
}

/** @brief Record header in a UDP ring; @c len payload bytes follow, padded to 4 bytes. */
typedef struct {
    uint32_t peer_ip;   /**< Sender (rx) or destination (tx) address. */
    uint16_t peer_port; /**< Sender or destination port. */
    uint16_t len;       /**< Payload length. */
} SockDgramHdr;

/** @brief Largest UDP payload that fits one 1500-byte frame: the MTU minus IP and UDP headers. */
#define SOCK_DGRAM_MAX 1472u
/** @brief Largest UDP payload; netd fragments anything over SOCK_DGRAM_MAX. */
#define SOCK_DGRAM_LIMIT 65507u

#endif /* PROTO_SOCKET_H */
