/**
 * @file
 * @brief Session protocol: how a client connects to any service that keeps per-client state.
 *
 * The client sends SESSION_OPEN on the service's public port, then the rest on the handle it gets
 * back: SESSION_BELL and SESSION_SHM if it wants them, and SESSION_START last.
 */

#ifndef PROTO_SESSION_H
#define PROTO_SESSION_H

#include <proto/msg.h>

/** @brief Begin. Carries a port the client owns; the reply carries the session's own port. */
#define SESSION_OPEN PROTO_OP(PROTO_SESSION, 1)
/** @brief Swap doorbells. Carries the client's event; the reply carries the service's. */
#define SESSION_BELL PROTO_OP(PROTO_SESSION, 2)
/** @brief Share memory. Carries the client's memory object. */
#define SESSION_SHM PROTO_OP(PROTO_SESSION, 3)
/** @brief Finish. The body after @c op, the reply and any handle are the service's own. */
#define SESSION_START PROTO_OP(PROTO_SESSION, 4)
/** @brief End the session. */
#define SESSION_CLOSE PROTO_OP(PROTO_SESSION, 5)

/** @brief A SESSION_OPEN reply. */
typedef struct {
    Err status;       /**< ZUZU_OK, ERR_BUSY if the service is full, or another error. */
    uint32_t shm_min; /**< Least shared memory the service takes, in bytes; 0 if none is needed. */
    uint32_t shm_max; /**< Most shared memory the service takes, in bytes; 0 if it takes none. */
} SessionOpenReply;
PROTO_REPLY(SessionOpenReply);

/** @brief A SESSION_BELL request. */
typedef struct {
    uint32_t op;   /**< SESSION_BELL. */
    uint32_t bits; /**< Bits the service signals on the client's event. */
} SessionBellRequest;
PROTO_REQUEST(SessionBellRequest);

/** @brief A SESSION_BELL reply. */
typedef struct {
    Err status;    /**< ZUZU_OK, or an error code. */
    uint32_t bits; /**< Bits the client signals on the service's event. */
} SessionBellReply;
PROTO_REPLY(SessionBellReply);

#endif /* PROTO_SESSION_H */
