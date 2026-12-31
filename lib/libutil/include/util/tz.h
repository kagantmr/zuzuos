/**
 * @file tz.h
 *
 * @brief Time zones: POSIX TZ rules such as "CET-1CEST,M3.5.0,M10.5.0/3", and calendar dates.
 *
 * A rule holds the zone's current offset and daylight saving dates, not its history, so times
 * from before a zone last changed its rules can be off.
 */

#ifndef UTIL_TZ_H
#define UTIL_TZ_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Longest zone abbreviation, including the terminator. */
#define TZ_ABBR_MAX 12

/** @brief How a daylight saving change names its day. */
typedef enum {
    TZ_DAY_MONTH_WEEK, /**< Mm.w.d: weekday @c wday of week @c week in @c month. */
    TZ_DAY_JULIAN,     /**< Jn: day 1 to 365, never counting 29 February. */
    TZ_DAY_ZERO,       /**< n: day 0 to 365, counting 29 February. */
} TzDayKind;

/** @brief When daylight saving starts or ends each year. */
typedef struct {
    TzDayKind kind; /**< Which of the fields below are used. */
    int32_t month;  /**< 1 to 12. */
    int32_t week;   /**< 1 to 5; 5 is the last one in the month. */
    int32_t wday;   /**< 0 (Sunday) to 6. */
    int32_t day;    /**< Day of the year. */
    int32_t secs;   /**< Local time of the change, in seconds after midnight; may be negative. */
} TzChange;

/** @brief A parsed rule. */
typedef struct {
    char std_abbr[TZ_ABBR_MAX]; /**< Abbreviation of standard time. */
    char dst_abbr[TZ_ABBR_MAX]; /**< Abbreviation of daylight saving time. */
    int32_t std_offset;         /**< Standard time minus UTC, in seconds. */
    int32_t dst_offset;         /**< Daylight saving time minus UTC, in seconds. */
    bool has_dst;               /**< Whether the zone has daylight saving time. */
    TzChange start;             /**< When it starts. */
    TzChange end;               /**< When it ends. */
} TzRule;

/** @brief A calendar date and time. */
typedef struct {
    int32_t year;  /**< Full year. */
    uint32_t mon;  /**< 1 to 12. */
    uint32_t day;  /**< 1 to 31. */
    uint32_t hour; /**< 0 to 23. */
    uint32_t min;  /**< 0 to 59. */
    uint32_t sec;  /**< 0 to 59. */
    uint32_t wday; /**< 0 (Sunday) to 6. */
} DateTime;

/**
 * @brief Parses a POSIX TZ rule.
 *
 * Daylight saving needs its dates spelled out; the names of zones are not known here.
 *
 * @param[in]  text The rule.
 * @param[out] out  Receives the parsed rule; only written on success.
 * @return true if @p text is a well-formed rule.
 */
bool ParseTzRule(const char *text, TzRule *out);

/**
 * @brief Finds a zone's offset from UTC at a moment.
 *
 * @param[in]  rule   The zone's rule.
 * @param[in]  unix_s The moment, as Unix time in seconds.
 * @param[out] abbr   Receives the abbreviation in force, which points into @p rule; may be NULL.
 * @return Local time minus UTC, in seconds.
 */
int32_t GetTzOffset(const TzRule *rule, int64_t unix_s, const char **abbr);

/**
 * @brief Splits a count of seconds since 1970 into a date and time.
 *
 * @param[in]  secs Seconds since 1970; add GetTzOffset() for local time.
 * @param[out] out  Receives the date and time.
 */
void UnixToDateTime(int64_t secs, DateTime *out);

#ifdef __cplusplus
}
#endif

#endif /* UTIL_TZ_H */
