/**
 * @file
 * @brief timesvc protocol: real time.
 */

#ifndef PROTO_TIME_H
#define PROTO_TIME_H

#include <proto/msg.h>

/** @brief Service name of timesvc. */
#define TIME_SERVICE "/svc/time"

/** @brief Get the time page: ProtoRequest in, ProtoReply and the page, read-only, out. */
#define TIME_GET_PAGE PROTO_OP(PROTO_TIME, 1)

/** @brief The page timesvc shares with its clients; ReadTimePage() reads it. */
typedef struct {
    uint32_t seq;      /**< Odd while timesvc is writing. */
    uint32_t synced;   /**< 0 until the first sync. */
    int64_t offset_us; /**< Unix time minus uptime, in microseconds. */
} TimePage;

#endif /* PROTO_TIME_H */
