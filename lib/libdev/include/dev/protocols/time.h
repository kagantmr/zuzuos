/**
 * @file
 * @brief Time service protocol.
 *
 */

#ifndef DEV_PROTOCOLS_TIME_H
#define DEV_PROTOCOLS_TIME_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <zuzu/err.h>
#include <zuzu/msg.h>
#include <zuzu/service.h>
#include <zuzu/types.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

/** @brief Service path of timesvc. */
#define TIME_SERVICE "/svc/time"
/** @brief Gap between two looks for timesvc in TimeRead(), in milliseconds. */
#define TIME_RETRY_MS 1000u

/** @brief Commands on timesvc's port; the first word of every request. */
typedef enum {
    TIME_GET_PAGE = 1, /**< Reply: an Err, granting the page read-only. */
} TimeCommand;

/** @brief The page timesvc shares read-only with its clients; read it with TimeNowUs(). */
typedef struct {
    uint32_t seq;      /**< Odd while timesvc is writing. */
    uint32_t synced;   /**< 0 until the first sync. */
    int64_t offset_us; /**< Unix time minus uptime, in microseconds. */
} TimePage;

/**
 * @brief Reads the current time.
 *
 * @param[in]  p   Page from TimeGetPage(), mapped read-only.
 * @param[out] out Receives the Unix time in microseconds, UTC; only written on success.
 * @return true on success, false until timesvc's first sync.
 */
static inline bool TimeNowUs(const TimePage *p, int64_t *out)
{
    uint32_t seq, synced;
    int64_t off;
    do {
        seq = __atomic_load_n(&p->seq, __ATOMIC_ACQUIRE);
        synced = ((const volatile TimePage *)p)->synced;
        off = ((const volatile TimePage *)p)->offset_us;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
    } while ((seq & 1u) || seq != __atomic_load_n(&p->seq, __ATOMIC_RELAXED));
    if (!synced)
        return false;
    *out = (int64_t)UptimeUs() + off;
    return true;
}

/**
 * @brief Asks timesvc for its time page.
 *
 * @param[in]  port Port of TIME_SERVICE.
 * @param[out] page Receives a handle to the page, for the caller to map read-only and close.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_IO The reply was malformed.
 */
static inline Err TimeGetPage(Handle port, Handle *page)
{
    uint32_t cmd = TIME_GET_PAGE;
    memcpy(GetMessageBox(), &cmd, sizeof(cmd));

    uint32_t reply_len = 0;
    Handle got = -1;
    Err rc = CallPort(port, sizeof(cmd), -1, &reply_len, &got);
    if (rc != ZUZU_OK)
        return rc;

    Err status = ERR_IO;
    if (reply_len >= sizeof(status))
        memcpy(&status, GetMessageBox(), sizeof(status));
    if (status == ZUZU_OK && got < 0)
        status = ERR_IO;
    if (status != ZUZU_OK) {
        if (got >= 0)
            HandleClose(got);
        return status;
    }
    *page = got;
    return ZUZU_OK;
}

/**
 * @brief Maps timesvc's page if the service is running; does not wait for it to start.
 *
 * @return The page, mapped for the rest of the program, or NULL.
 */
static inline const TimePage *TimeMapPage(void)
{
    Handle port = LookupService(TIME_SERVICE);
    if (port < 0)
        return NULL;
    Handle page = -1;
    Err rc = TimeGetPage(port, &page);
    HandleClose(port);
    if (rc != ZUZU_OK)
        return NULL;
    void *va = MemMap(page, 0, PROT_READ);
    if (PtrIsErr(va)) {
        HandleClose(page);
        return NULL;
    }
    return (const TimePage *)va;
}

/**
 * @brief Reads the current time, finding timesvc on first use.
 *
 * Never waits for timesvc to start or to sync. While it is not running, it is looked up again at
 * most every TIME_RETRY_MS.
 *
 * @param[out] out Receives the Unix time in microseconds, UTC; only written on success.
 * @return true on success, false while the time is not known.
 */
static inline bool TimeRead(int64_t *out)
{
    static const TimePage *page;
    static uint64_t next_try_ms;
    if (!page) {
        uint64_t now = UptimeMs();
        if (now < next_try_ms)
            return false;
        next_try_ms = now + TIME_RETRY_MS;
        page = TimeMapPage();
    }
    return page && TimeNowUs(page, out);
}

#ifdef __cplusplus
}
#endif

#endif /* DEV_PROTOCOLS_TIME_H */
