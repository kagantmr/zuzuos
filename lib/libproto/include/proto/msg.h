/**
 * @file
 * @brief The message format every zuzuOS protocol follows.
 *
 * - A request starts with a 32-bit op made by PROTO_OP(); a reply starts with an Err.
 * - Fields are fixed-width integers or byte arrays: no pointers, enums or size_t.
 * - A message carries at most one handle. The op's comment says which, or none.
 * - A receiver ignores bytes past the struct it knows, so a protocol grows by appending fields.
 * - Data that does not fit MSG_BUF_SIZE goes through a session's shared memory.
 * - Every request gets a reply, even a malformed one.
 */

#ifndef PROTO_MSG_H
#define PROTO_MSG_H

#include <stddef.h>
#include <stdint.h>
#include <zuzu/err.h>
#include <zuzu/tls.h>
#include <zuzu/types.h>

/** @brief Protocol numbers, the high half of every op. */
typedef enum {
    PROTO_SESSION = 1,   /**< Opening and closing sessions, on any service. */
    PROTO_NAME = 2,      /**< nsvc: registering and finding services. */
    PROTO_DEVICE = 3,    /**< devsvc: requesting devices. */
    PROTO_FS = 4,        /**< fsd: files and directories. */
    PROTO_NET = 5,       /**< netd: interfaces, routes and NAT. */
    PROTO_SOCKET = 6,    /**< netd: sockets. */
    PROTO_NIC = 7,       /**< netd: network drivers. */
    PROTO_TTY = 8,       /**< ttysvc: terminals. */
    PROTO_LOG = 9,       /**< logsvc: writing and reading the log. */
    PROTO_RND = 10,      /**< rndsvc: random numbers. */
    PROTO_TIME = 11,     /**< timesvc: real time. */
    PROTO_GFX = 12,      /**< gfxsvc: framebuffer clients. */
    PROTO_GFXDRV = 13,   /**< gfxsvc: display drivers. */
    PROTO_INPUT = 14,    /**< gfxsvc: input drivers. */
    PROTO_WM = 15,       /**< wm: windows. */
    PROTO_BLOCK = 16,    /**< Block device drivers. */
    PROTO_MBOX = 17,     /**< mboxdrv: firmware properties. */
    PROTO_MON = 18,      /**< monsvc: crashing drivers for testing. */
    PROTO_USER = 0x8000, /**< First number free for programs outside zuzuOS. */
} ProtoId;

/** @brief The op numbered @p n, from 1, of protocol @p proto. */
#define PROTO_OP(proto, n) (((uint32_t)(proto) << 16) | (uint32_t)(n))
/** @brief The ProtoId an op belongs to. */
#define PROTO_OF(op) ((uint32_t)(op) >> 16)

#ifdef __cplusplus
/** @brief Compile-time check that works in C and C++. */
#define PROTO_ASSERT(cond, text) static_assert(cond, text)
#else
/** @brief Compile-time check that works in C and C++. */
#define PROTO_ASSERT(cond, text) _Static_assert(cond, text)
#endif

/** @brief Checks that @p type is a valid request: starts with @c op and fits one message. */
#define PROTO_REQUEST(type)                                                                        \
    PROTO_ASSERT(offsetof(type, op) == 0 && sizeof(type) <= MSG_BUF_SIZE, #type)
/** @brief Checks that @p type is a valid reply: starts with @c status and fits one message. */
#define PROTO_REPLY(type)                                                                          \
    PROTO_ASSERT(offsetof(type, status) == 0 && sizeof(type) <= MSG_BUF_SIZE, #type)

/** @brief A request with no arguments. */
typedef struct {
    uint32_t op; /**< The op. */
} ProtoRequest;

/** @brief A reply with no results. */
typedef struct {
    Err status; /**< ZUZU_OK, or an error code. */
} ProtoReply;

#endif /* PROTO_MSG_H */
