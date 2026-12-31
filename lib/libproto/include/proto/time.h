/**
 * @file
 * @brief timesvc protocol: the time in UTC and the system time zone, on a shared page.
 */

#ifndef PROTO_TIME_H
#define PROTO_TIME_H

#include <proto/msg.h>

/** @brief Service name of timesvc. */
#define TIME_SERVICE "/svc/time"

/** @brief Get the time page: ProtoRequest in, ProtoReply and the page, read-only, out. */
#define TIME_GET_PAGE PROTO_OP(PROTO_TIME, 1)

/** @brief Set the system time zone: TimeSetZoneRequest in, ProtoReply out. */
#define TIME_SET_ZONE PROTO_OP(PROTO_TIME, 2)

/** @brief Longest zone name, including the terminator. */
#define TIME_ZONE_NAME_MAX 40
/** @brief Longest zone rule, including the terminator. */
#define TIME_ZONE_RULE_MAX 64

/** @brief A time zone. */
typedef struct {
    char name[TIME_ZONE_NAME_MAX]; /**< tz database name, such as "Europe/Paris". */
    char rule[TIME_ZONE_RULE_MAX]; /**< POSIX TZ rule; ParseTzRule() reads it. */
} TimeZone;

/** @brief TIME_SET_ZONE request. */
typedef struct {
    uint32_t op;   /**< TIME_SET_ZONE. */
    TimeZone zone; /**< The new zone; both strings must be terminated. */
} TimeSetZoneRequest;
PROTO_REQUEST(TimeSetZoneRequest);

/** @brief The page timesvc shares with its clients; ReadTimePage() and ReadTimeZonePage() read it.
 */
typedef struct {
    uint32_t seq;      /**< Odd while timesvc is writing. */
    uint32_t synced;   /**< 0 until the first sync. */
    int64_t offset_us; /**< Unix time minus uptime, in microseconds. */
    TimeZone zone;     /**< System time zone; UTC until one is set. */
} TimePage;

#endif /* PROTO_TIME_H */
