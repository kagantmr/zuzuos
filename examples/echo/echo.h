/**
 * @file
 * @brief Echo protocol: a session that upper-cases text and counts the bytes.
 */

#ifndef ECHO_H
#define ECHO_H

#include <proto/msg.h>

/** @brief Service name. */
#define ECHO_SERVICE "/svc/echo"

/** @brief Upper-case @c len bytes of the shared memory in place: EchoRequest in, EchoReply out. */
#define ECHO_SEND PROTO_OP(PROTO_USER, 1)

/** @brief An ECHO_SEND request. */
typedef struct {
    uint32_t op;  /**< ECHO_SEND. */
    uint32_t len; /**< Bytes in the shared memory. */
} EchoRequest;
PROTO_REQUEST(EchoRequest);

/** @brief An ECHO_SEND reply. */
typedef struct {
    Err status;     /**< ZUZU_OK, or an error code. */
    uint32_t total; /**< Bytes this session has echoed so far. */
} EchoReply;
PROTO_REPLY(EchoReply);

#endif /* ECHO_H */
