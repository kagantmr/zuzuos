/**
 * @file
 * @brief Random numbers from rndsvc.
 */

#ifndef RND_RND_H
#define RND_RND_H

#include <proto/rnd.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Gets random bytes. Waits until rndsvc is seeded.
 *
 * @param[in]  port Port of RND_SERVICE.
 * @param[out] buf  Receives the bytes; only written on success.
 * @param[in]  len  Bytes wanted, at most RND_DATA_MAX.
 * @return ZUZU_OK, ERR_OVERFLOW if @p len is too large, or another error code.
 */
Err GetRandom(Handle port, void *buf, size_t len);

/**
 * @brief Adds entropy to rndsvc's pool.
 *
 * @param[in] port   Port of RND_SERVICE.
 * @param[in] source Where the bytes came from.
 * @param[in] credit Entropy claimed for them, in bits, at most 8 per byte.
 * @param[in] buf    Bytes to mix in.
 * @param[in] len    Bytes in @p buf, at most RND_DATA_MAX.
 * @return ZUZU_OK, ERR_OVERFLOW if @p len is too large, or another error code.
 */
Err AddEntropy(Handle port, RndSource source, uint32_t credit, const void *buf, size_t len);

/**
 * @brief Reads rndsvc's seed level and counters.
 *
 * @param[in]  port Port of RND_SERVICE.
 * @param[out] out  Receives them; only meaningful on success.
 * @return ZUZU_OK, or an error code.
 */
Err GetRandomStatus(Handle port, RndStatusReply *out);

#ifdef __cplusplus
}
#endif

#endif /* RND_RND_H */
