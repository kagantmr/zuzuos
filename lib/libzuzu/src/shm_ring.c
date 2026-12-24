/**
 * @file shm_ring.c
 * @brief Implementation of the shared-memory ring buffers.
 */

#include <cpu/barrier.h>
#include <zuzu/shm_ring.h>

void InitShmRing(ShmRingHdr *r, uint32_t size)
{
    r->size = size;
    r->head = 0;
    r->tail = 0;
}

uint32_t LoadShmRingHead(const ShmRingHdr *r)
{
    uint32_t head = r->head;
    ArchDmb();
    return head;
}

uint32_t LoadShmRingTail(const ShmRingHdr *r)
{
    uint32_t tail = r->tail;
    ArchDmb();
    return tail;
}

void PublishShmRingHead(ShmRingHdr *r, uint32_t head)
{
    ArchDmb();
    r->head = head;
}

void PublishShmRingTail(ShmRingHdr *r, uint32_t tail)
{
    ArchDmb();
    r->tail = tail;
}

uint32_t GetShmRingAvail(const ShmRingHdr *r)
{
    uint32_t avail = LoadShmRingHead(r) - r->tail;
    return avail > r->size ? r->size : avail;
}

uint32_t GetShmRingFree(const ShmRingHdr *r)
{
    uint32_t avail = r->head - LoadShmRingTail(r);
    return avail > r->size ? 0 : r->size - avail;
}

void WriteShmRingAt(uint8_t *data, uint32_t size, uint32_t pos, const void *src, uint32_t n)
{
    uint32_t off = pos & (size - 1);
    uint32_t first = n < size - off ? n : size - off;
    __builtin_memcpy(data + off, src, first);
    __builtin_memcpy(data, (const uint8_t *)src + first, n - first);
}

void ReadShmRingAt(const uint8_t *data, uint32_t size, uint32_t pos, void *dst, uint32_t n)
{
    uint32_t off = pos & (size - 1);
    uint32_t first = n < size - off ? n : size - off;
    __builtin_memcpy(dst, data + off, first);
    __builtin_memcpy((uint8_t *)dst + first, data, n - first);
}

uint32_t PushShmRing(ShmRingHdr *r, uint8_t *data, const void *src, uint32_t len)
{
    uint32_t cap = GetShmRingFree(r);
    if (len > cap)
        len = cap;
    WriteShmRingAt(data, r->size, r->head, src, len);
    PublishShmRingHead(r, r->head + len);
    return len;
}

uint32_t PopShmRing(ShmRingHdr *r, const uint8_t *data, void *dst, uint32_t len)
{
    uint32_t cap = GetShmRingAvail(r);
    if (len > cap)
        len = cap;
    ReadShmRingAt(data, r->size, r->tail, dst, len);
    PublishShmRingTail(r, r->tail + len);
    return len;
}
