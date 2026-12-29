/**
 * @file
 * @brief A ring of whole records, the store behind the log's history.
 */

#ifndef LOGSVC_RING_H
#define LOGSVC_RING_H

#include <proto/log.h>
#include <stdbool.h>
#include <stdint.h>

/** @brief A byte ring that holds whole records and evicts the oldest first. */
typedef struct {
    uint8_t *buf;   /**< Storage. */
    uint32_t size;  /**< Bytes in @c buf. */
    uint32_t start; /**< Offset in @c buf of the oldest record. */
    uint32_t used;  /**< Bytes taken by records. */
    uint32_t count; /**< Records held. */
    uint64_t base;  /**< Absolute position of the oldest record; grows as records are evicted. */
} Ring;

/** @brief A record found in a ring. */
typedef struct {
    bool ok;       /**< A record was found. */
    uint64_t pos;  /**< Its absolute position in the ring. */
    LogEntryHdr h; /**< Its header. */
} Found;

/**
 * @brief Whether sequence number @p a comes before @p b, allowing for wraparound.
 *
 * @param[in] a A sequence number.
 * @param[in] b Another.
 * @return true if @p a is earlier.
 */
bool SeqLess(uint32_t a, uint32_t b);

/**
 * @brief Copies bytes out of a ring, wrapping.
 *
 * @param[in]  r   The ring.
 * @param[in]  off Offset from the oldest record.
 * @param[out] dst Destination.
 * @param[in]  n   How many.
 */
void RingGet(const Ring *r, uint32_t off, void *dst, uint32_t n);

/**
 * @brief Stores a record, evicting the oldest records until it fits.
 *
 * @param[in,out] r   The ring.
 * @param[in]     h   The record's header.
 * @param[in]     msg The message, @p h->length bytes.
 */
void RingAppend(Ring *r, const LogEntryHdr *h, const uint8_t *msg);

/**
 * @brief Finds the first record at or after a position whose sequence number is at least @p seq.
 *
 * @param[in]     r   The ring.
 * @param[in,out] pos Where to start; moved past records that are too old.
 * @param[in]     seq First sequence number wanted.
 * @return The record, with ok false if there is none.
 */
Found RingFind(const Ring *r, uint64_t *pos, uint32_t seq);

#endif /* LOGSVC_RING_H */
