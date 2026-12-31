/**
 * @file
 * @brief A ring of whole records.
 */

#include "ring.h"
#include <string.h>

/**
 * @brief Whether sequence number @p a comes before @p b, allowing for wraparound.
 * @param[in] a A sequence number.
 * @param[in] b Another.
 * @return true if @p a is earlier.
 */
bool SeqLess(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }

/**
 * @brief Copy bytes into a ring, wrapping.
 * @param[in] r   The ring.
 * @param[in] off Offset from the oldest record.
 * @param[in] src Bytes to copy.
 * @param[in] n   How many.
 */
static void RingPut(const Ring *r, uint32_t off, const void *src, uint32_t n)
{
    uint32_t at = (r->start + off) % r->size;
    uint32_t first = r->size - at < n ? r->size - at : n;
    memcpy(r->buf + at, src, first);
    memcpy(r->buf, (const uint8_t *)src + first, n - first);
}

/**
 * @brief Copy bytes out of a ring, wrapping.
 * @param[in]  r   The ring.
 * @param[in]  off Offset from the oldest record.
 * @param[out] dst Destination.
 * @param[in]  n   How many.
 */
void RingGet(const Ring *r, uint32_t off, void *dst, uint32_t n)
{
    uint32_t at = (r->start + off) % r->size;
    uint32_t first = r->size - at < n ? r->size - at : n;
    memcpy(dst, r->buf + at, first);
    memcpy((uint8_t *)dst + first, r->buf, n - first);
}

/**
 * @brief Drop the oldest record of a ring.
 * @param[in] r The ring, not empty.
 */
static void RingEvict(Ring *r)
{
    LogEntryHdr h;
    RingGet(r, 0, &h, sizeof(h));
    uint32_t size = (uint32_t)LOG_ENTRY_SIZE(h.length);
    r->start = (r->start + size) % r->size;
    r->used -= size;
    r->count--;
    r->base += size;
}

/**
 * @brief Store a record, evicting the oldest records until it fits.
 * @param[in] r   The ring.
 * @param[in] h   The record's header.
 * @param[in] msg The message, @p h->length bytes.
 */
void RingAppend(Ring *r, const LogEntryHdr *h, const uint8_t *msg)
{
    uint32_t size = (uint32_t)LOG_ENTRY_SIZE(h->length);
    if (size > r->size)
        return;
    while (r->size - r->used < size)
        RingEvict(r);

    static const uint8_t zeros[8];
    RingPut(r, r->used, h, sizeof(*h));
    RingPut(r, r->used + (uint32_t)sizeof(*h), msg, h->length);
    uint32_t tail = size - (uint32_t)sizeof(*h) - h->length;
    RingPut(r, r->used + (uint32_t)sizeof(*h) + h->length, zeros, tail);
    r->used += size;
    r->count++;
}

/**
 * @brief Find the first record at or after a position whose sequence number is at least @p seq.
 * @param[in]     r   The ring.
 * @param[in,out] pos Where to start; moved past records that are too old.
 * @param[in]     seq First sequence number wanted.
 * @return The record, with ok false if there is none.
 */
Found RingFind(const Ring *r, uint64_t *pos, uint32_t seq)
{
    Found f = {0};
    if (*pos < r->base)
        *pos = r->base;
    uint32_t off = (uint32_t)(*pos - r->base);
    while (off < r->used) {
        RingGet(r, off, &f.h, sizeof(f.h));
        if (!SeqLess(f.h.seq, seq)) {
            f.ok = true;
            f.pos = r->base + off;
            return f;
        }
        off += (uint32_t)LOG_ENTRY_SIZE(f.h.length);
        *pos = r->base + off;
    }
    f.ok = false;
    return f;
}
