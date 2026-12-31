/**
 * @file
 * @brief Single-producer, single-consumer ring of Ethernet frames between a NIC driver and netd.
 */

#ifndef NET_PACKETRING_H
#define NET_PACKETRING_H

#include <proto/nic.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Producer: copies a frame into the ring.
 *
 * @param[in,out] r   Ring.
 * @param[in]     src Frame bytes.
 * @param[in]     len Frame length, at most NIC_FRAME_SIZE.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_OVERFLOW @p r or @p src is NULL, or @p len is too large.
 * @retval ERR_BUFFULL  The ring is full.
 */
Err PushPacket(NicRing *r, const void *src, uint32_t len);

/**
 * @brief Producer: returns the next free slot to fill in place, without copying.
 *
 * Fill in its data and len, then call CommitPacket().
 *
 * @param[in] r Ring.
 * @return The slot, or NULL if the ring is full or @p r is NULL.
 */
NicFrame *ReservePacket(NicRing *r);

/**
 * @brief Producer: publishes the slot from ReservePacket().
 *
 * @param[in,out] r Ring.
 */
void CommitPacket(NicRing *r);

/**
 * @brief Consumer: returns the oldest frame to read in place, without copying.
 *
 * Call ConsumePacket() when done with it.
 *
 * @param[in] r Ring.
 * @return The slot, or NULL if the ring is empty or @p r is NULL. Its length is the producer's
 *         word: check it against NIC_FRAME_SIZE.
 */
NicFrame *PeekPacket(NicRing *r);

/**
 * @brief Consumer: releases the slot from PeekPacket() back to the producer.
 *
 * @param[in,out] r Ring.
 */
void ConsumePacket(NicRing *r);

#ifdef __cplusplus
}
#endif

#endif /* NET_PACKETRING_H */
