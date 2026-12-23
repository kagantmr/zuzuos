/**
 * @file
 * @brief Random number service protocol ("/svc/rnd").
 *
 * rndsvc blends the entropy that drivers send it and hands out random bytes.
 * Requests and replies travel in the message buffer.
 */

#ifndef DEV_PROTOCOLS_RND_H
#define DEV_PROTOCOLS_RND_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <zuzu/err.h>
#include <zuzu/msg.h>
#include <zuzu/types.h>
#include <zuzu/zuzu.h>

/** @brief Service path of rndsvc. */
#define RND_SERVICE "/svc/rnd"

/** @brief Add entropy to the pool. RndAddRequest in, an Err out. */
#define RND_ADD 1
/** @brief Get random bytes. RndGetRequest in, RndGetReply out. */
#define RND_GET 2
/** @brief Get the seed level and counters. A bare command in, RndStatus out. */
#define RND_STATUS 3

/** @brief Entropy source: a hardware random number generator. */
#define RND_SRC_HW 1
/** @brief Entropy source: timing jitter. */
#define RND_SRC_JITTER 2
/** @brief Entropy source: values that only tell machines apart, such as the MAC and uptime. */
#define RND_SRC_BOOT 3
/** @brief One more than the highest RND_SRC_*, for arrays indexed by source. */
#define RND_SRC_COUNT 4

/** @brief Most bytes one request can add or get. */
#define RND_DATA_MAX 256u

/** @brief An RND_ADD request, in the message buffer. */
typedef struct {
    uint32_t cmd;               /**< RND_ADD. */
    uint32_t source;            /**< RND_SRC_*. */
    uint32_t credit;            /**< Entropy claimed for @c data, in bits, at most 8 per byte. */
    uint32_t len;               /**< Bytes in @c data, at most RND_DATA_MAX. */
    uint8_t data[RND_DATA_MAX]; /**< Bytes to mix in. */
} RndAddRequest;

/** @brief An RND_GET request, in the message buffer. */
typedef struct {
    uint32_t cmd; /**< RND_GET. */
    uint32_t len; /**< Bytes wanted, at most RND_DATA_MAX. */
} RndGetRequest;

/** @brief The reply to RND_GET, in the message buffer. */
typedef struct {
    Err status;                 /**< ZUZU_OK, or why there are no bytes. */
    uint32_t len;               /**< Bytes in @c data. */
    uint8_t data[RND_DATA_MAX]; /**< Random bytes. */
} RndGetReply;

/** @brief How well rndsvc is seeded. */
typedef enum {
    RND_LEVEL_NONE,   /**< Not seeded: RND_GET calls wait. */
    RND_LEVEL_WEAK,   /**< Seeded from software sources only. */
    RND_LEVEL_STRONG, /**< Seeded from a hardware source. */
} RndLevel;

/** @brief What one entropy source has contributed. */
typedef struct {
    uint64_t last_ms; /**< Uptime of the latest addition, in milliseconds. */
    uint32_t adds;    /**< Additions so far. */
    uint32_t bytes;   /**< Bytes added so far. */
} RndSourceStatus;

/** @brief The reply to RND_STATUS, in the message buffer. */
typedef struct {
    Err status;                              /**< ZUZU_OK. */
    uint32_t level;                          /**< RndLevel. */
    uint32_t reseeds;                        /**< Times the key was made afresh from the pool. */
    uint32_t hw_bits;                        /**< Hardware credit towards the next reseed. */
    uint64_t reseed_ms;                      /**< Uptime of the latest reseed, in milliseconds. */
    uint64_t gets;                           /**< RND_GET calls answered with bytes. */
    uint64_t bytes_out;                      /**< Random bytes handed out. */
    RndSourceStatus source[RND_SRC_COUNT];   /**< Contributions, indexed by RND_SRC_*. */
} RndStatus;

_Static_assert(sizeof(RndStatus) <= 512, "RndStatus must fit the message buffer");
_Static_assert(sizeof(RndAddRequest) <= 512, "RndAddRequest must fit the message buffer");
_Static_assert(sizeof(RndGetReply) <= 512, "RndGetReply must fit the message buffer");

/**
 * @brief Gets random bytes from rndsvc.
 *
 * Blocks until rndsvc is seeded. @p buf is only written on success.
 *
 * @param[in]  port Port of RND_SERVICE.
 * @param[out] buf  Receives @p len random bytes.
 * @param[in]  len  Bytes wanted, at most RND_DATA_MAX.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_OVERFLOW @p len is too large.
 * @retval ERR_IO       The reply was malformed.
 */
static inline Err RndGet(Handle port, uint8_t *buf, size_t len)
{
    if (len > RND_DATA_MAX)
        return ERR_OVERFLOW;

    RndGetRequest *req = (RndGetRequest *)GetMessageBox();
    req->cmd = RND_GET;
    req->len = (uint32_t)len;

    uint32_t reply_len = 0;
    Err rc = CallPort(port, sizeof(*req), -1, &reply_len, NULL);
    if (rc != ZUZU_OK)
        return rc;

    const RndGetReply *rep = (const RndGetReply *)GetMessageBox();
    if (reply_len < sizeof(rep->status))
        return ERR_IO;
    if (rep->status != ZUZU_OK)
        return rep->status;
    if (reply_len < offsetof(RndGetReply, data) + len || rep->len != len)
        return ERR_IO;
    memcpy(buf, rep->data, len);
    return ZUZU_OK;
}

/**
 * @brief Adds entropy to rndsvc's pool.
 *
 * @param[in] port   Port of RND_SERVICE.
 * @param[in] buf    Bytes to mix in.
 * @param[in] source Where they came from, RND_SRC_*.
 * @param[in] credit Entropy claimed for them, in bits, at most 8 per byte.
 * @param[in] len    Bytes in @p buf, at most RND_DATA_MAX.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_OVERFLOW @p len is too large.
 * @retval ERR_IO       The reply was malformed.
 */
static inline Err RndAdd(Handle port, const uint8_t *buf, uint32_t source, uint32_t credit,
                         size_t len)
{
    if (len > RND_DATA_MAX)
        return ERR_OVERFLOW;

    RndAddRequest *req = (RndAddRequest *)GetMessageBox();
    req->cmd = RND_ADD;
    req->source = source;
    req->credit = credit;
    req->len = (uint32_t)len;
    memcpy(req->data, buf, len);

    uint32_t reply_len = 0;
    Err rc = CallPort(port, (uint32_t)(offsetof(RndAddRequest, data) + len), -1, &reply_len, NULL);
    if (rc != ZUZU_OK)
        return rc;

    Err status;
    if (reply_len < sizeof(status))
        return ERR_IO;
    memcpy(&status, GetMessageBox(), sizeof(status));
    return status;
}

/**
 * @brief Reads rndsvc's seed level and counters.
 *
 * @param[in]  port Port of RND_SERVICE.
 * @param[out] out  Receives the status; only written on success.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_IO The reply was malformed.
 */
static inline Err RndGetStatus(Handle port, RndStatus *out)
{
    uint32_t cmd = RND_STATUS;
    memcpy(GetMessageBox(), &cmd, sizeof(cmd));

    uint32_t reply_len = 0;
    Err rc = CallPort(port, sizeof(cmd), -1, &reply_len, NULL);
    if (rc != ZUZU_OK)
        return rc;

    Err status;
    if (reply_len < sizeof(status))
        return ERR_IO;
    memcpy(&status, GetMessageBox(), sizeof(status));
    if (status != ZUZU_OK)
        return status;
    if (reply_len < sizeof(*out))
        return ERR_IO;
    memcpy(out, GetMessageBox(), sizeof(*out));
    return ZUZU_OK;
}

#ifdef __cplusplus
}
#endif

#endif /* DEV_PROTOCOLS_RND_H */
