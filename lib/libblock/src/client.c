/**
 * @file
 * @brief Client side of block devices.
 */

#include <block/client.h>
#include <msg/client.h>

Err OpenBlockDevice(BlockDev *dev, const char *name, Duration timeout)
{
    *dev = (BlockDev){.port = HANDLE_NONE, .buf.mem = HANDLE_NONE};
    TRY(FindService(name, timeout, &dev->port));
    ProtoRequest req = {.op = BLOCK_OPEN};
    BlockOpenReply rep;
    Handle mem;
    CallSpec call = {
        .req = &req, .req_len = sizeof(req), .rep = &rep, .rep_size = sizeof(rep), .take = &mem};
    Err rc = CallServiceEx(dev->port, &call);
    if (rc == ZUZU_OK) {
        rc = MapSharedMemory(&dev->buf, mem, PROT_READ | PROT_WRITE);
        if (rc != ZUZU_OK)
            CloseHandle(&mem);
    }
    if (rc == ZUZU_OK && (rep.block_size != BLOCK_BYTES || dev->buf.size < BLOCK_BYTES))
        rc = ERR_BADTYPE;
    if (rc != ZUZU_OK) {
        CloseBlockDevice(dev);
        return rc;
    }
    dev->block_count = rep.block_count;
    return ZUZU_OK;
}

Err ReadBlocks(const BlockDev *dev, uint32_t lba, uint32_t count)
{
    BlockRequest req = {.op = BLOCK_READ, .lba = lba, .count = count};
    return CallService(dev->port, &req, sizeof(req), NULL, 0);
}

Err WriteBlocks(const BlockDev *dev, uint32_t lba, uint32_t count)
{
    BlockRequest req = {.op = BLOCK_WRITE, .lba = lba, .count = count};
    return CallService(dev->port, &req, sizeof(req), NULL, 0);
}

void CloseBlockDevice(BlockDev *dev)
{
    FreeSharedMemory(&dev->buf);
    CloseHandle(&dev->port);
}
