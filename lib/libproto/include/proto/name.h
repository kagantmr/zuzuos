/**
 * @file
 * @brief The name service: registering services and finding them.
 *
 * Every program starts with the name service's port as NAME_PORT.
 */

#ifndef PROTO_NAME_H
#define PROTO_NAME_H

#include <proto/msg.h>

/** @brief Handle of the name service's port, in every program. */
#define NAME_PORT 0
/** @brief Longest service name in bytes, with its NUL. */
#define NAME_MAX_LEN 64

/** @brief Ops of the name service. */
enum {
    /** @brief NameRequest with the port to register -> ProtoReply; ERR_DUPLICATE if taken. */
    NAME_REGISTER = PROTO_OP(PROTO_NAME, 1),
    /** @brief NameRequest -> ProtoReply with the service's port; ERR_NOENT if there is none. */
    NAME_FIND = PROTO_OP(PROTO_NAME, 2),
};

/** @brief Request of NAME_REGISTER and NAME_FIND. */
typedef struct {
    uint32_t op;             /**< The op. */
    char name[NAME_MAX_LEN]; /**< Service name, NUL-terminated. */
} NameRequest;
PROTO_REQUEST(NameRequest);

#endif /* PROTO_NAME_H */
