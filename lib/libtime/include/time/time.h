/**
 * @file
 * @brief Real time from timesvc.
 */

#ifndef TIME_TIME_H
#define TIME_TIME_H

#include <proto/time.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Gap between two looks for timesvc in ReadTime(), in milliseconds. */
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
 * @brief Reads the current time, finding timesvc on first use.
 *
 * Never waits for timesvc to start or to sync. While it is not running, it is looked up again at
 * most every TIME_RETRY_MS.
 *
 * @param[out] out Receives the Unix time in microseconds, UTC; only written on success.
 * @return true on success, false while the time is not known.
 */
bool ReadTime(int64_t *out);

#ifdef __cplusplus
}
#endif

#endif /* TIME_TIME_H */
