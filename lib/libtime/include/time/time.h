/**
 * @file
 * @brief Real time and the system time zone, from timesvc.
 */

#ifndef TIME_TIME_H
#define TIME_TIME_H

#include <proto/time.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Gap between two looks for timesvc in FindTimePage(), in milliseconds. */
#define TIME_RETRY_MS 1000u

/**
 * @brief Maps timesvc's page if the service is running; does not wait for it to start.
 *
 * @return The page, mapped for the rest of the program, or NULL.
 */
const TimePage *MapTimePage(void);

/**
 * @brief Reads the current time.
 *
 * @param[in]  p   Page from MapTimePage().
 * @param[out] out Receives the Unix time in microseconds, UTC; only written on success.
 * @return true on success, false until timesvc's first sync.
 */
bool ReadTimePage(const TimePage *p, int64_t *out);

/**
 * @brief Reads the system time zone.
 *
 * @param[in]  p   Page from MapTimePage().
 * @param[out] out Receives the zone.
 */
void ReadTimeZonePage(const TimePage *p, TimeZone *out);

/**
 * @brief Finds timesvc's page on first use and keeps it.
 *
 * Never waits for timesvc to start. While it is not running, it is looked up again at most every
 * TIME_RETRY_MS.
 *
 * @return The page, or NULL while timesvc is not running.
 */
const TimePage *FindTimePage(void);

/**
 * @brief Reads the current time, finding timesvc on first use.
 *
 * Never waits for timesvc to start or to sync; see FindTimePage().
 *
 * @param[out] out Receives the Unix time in microseconds, UTC; only written on success.
 * @return true on success, false while the time is not known.
 */
bool ReadTime(int64_t *out);

/**
 * @brief Reads the system time zone, finding timesvc on first use.
 *
 * @param[out] out Receives the zone; only written on success.
 * @return true on success, false while timesvc is not running.
 */
bool ReadTimeZone(TimeZone *out);

/**
 * @brief Sets the system time zone until the next boot.
 *
 * Panels and other programs that read the zone each time follow at once; newlib programs that are
 * already running keep the zone they started with.
 *
 * @param[in] zone The zone; both strings must be terminated.
 * @return ZUZU_OK, ERR_NOENT if timesvc is not running, ERR_BADARG if the rule is not a valid
 *         POSIX TZ rule, or another error code.
 */
Err SetTimeZone(const TimeZone *zone);

#ifdef __cplusplus
}
#endif

#endif /* TIME_TIME_H */
