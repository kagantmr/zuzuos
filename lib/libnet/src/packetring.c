/**
 * @file
 * @brief Single-producer, single-consumer frame ring.
 */

#include <cpu/barrier.h>
#include <net/packetring.h>
#include <string.h>

/** @brief Keeps an index inside the ring, whatever the other side wrote. */
#define SLOT(i) ((i) % NIC_RING_DEPTH)

Err PacketRingPush(NicRing *r, const void *src, uint32_t len)
{
    if (!r || !src || len > NIC_FRAME_SIZE)
        return ERR_OVERFLOW;
    NicFrame *f = PacketRingReserve(r);
    if (!f)
        return ERR_BUFFULL;
    f->len = len;
    memcpy(f->data, src, len);
    PacketRingCommit(r);
    return ZUZU_OK;
}

NicFrame *PacketRingReserve(NicRing *r)
{
    if (!r || SLOT(r->head + 1) == SLOT(r->tail))
        return NULL;
    return &r->slots[SLOT(r->head)];
}

void PacketRingCommit(NicRing *r)
{
    ArchDmb();
    r->head = SLOT(r->head + 1);
}

NicFrame *PacketRingPeek(NicRing *r)
{
    if (!r)
        return NULL;
    uint32_t tail = SLOT(r->tail);
    if (SLOT(r->head) == tail)
        return NULL;
    ArchDmb();
    return &r->slots[tail];
}

void PacketRingConsume(NicRing *r)
{
    ArchDmb();
    r->tail = SLOT(r->tail + 1);
}
