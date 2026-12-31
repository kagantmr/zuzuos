/**
 * @file
 * @brief monsvc protocol: crashing drivers for testing. Only served with CONFIG_CRASH_TOOL.
 */

#ifndef PROTO_MON_H
#define PROTO_MON_H

#include <proto/msg.h>

/** @brief Service name of monsvc. */
#define MON_SERVICE "/svc/mon"

/**
 * @brief Kill a driver: MonCrashRequest in, ProtoReply out. ERR_NOENT if no such program runs,
 * ERR_NOPERM if it has no restart flag. A new request replaces one still waiting.
 */
#define MON_CRASH PROTO_OP(PROTO_MON, 1)

/** @brief Longest program name in bytes, with its NUL. */
#define MON_NAME_MAX 32u

/** @brief An MON_CRASH request. */
typedef struct {
    uint32_t op;             /**< MON_CRASH. */
    uint32_t delay_ms;       /**< Milliseconds to wait first. */
    char name[MON_NAME_MAX]; /**< The program's base name, NUL-terminated. */
} MonCrashRequest;
PROTO_REQUEST(MonCrashRequest);

#endif /* PROTO_MON_H */
