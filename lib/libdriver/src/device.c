/**
 * @file
 * @brief Device drivers.
 */

#include <driver/device.h>
#include <msg/client.h>
#include <proto/device.h>
#include <string.h>
#include <zuzu/zuzu.h>

/** @brief Bit DeviceWaitIrq() waits for. */
#define IRQ_BIT 0u

/**
 * @brief Asks the device service for a device.
 *
 * @param[in,out] dev    Receives the handle and the index.
 * @param[in]     compat Compatible strings, best first.
 * @param[in]     count  Number of strings.
 * @param[in]     nth    Matches to skip.
 * @return ZUZU_OK, or an error code.
 */
static Err Get(Device *dev, const char *const *compat, uint32_t count, uint32_t nth)
{
    if (count == 0 || count > DEVICE_COMPAT_MAX)
        return ERR_BADARG;
    DeviceGetRequest req = {.op = DEVICE_GET, .nth = nth, .count = count};
    for (uint32_t i = 0; i < count; i++) {
        size_t len = strlen(compat[i]);
        if (len >= DEVICE_COMPAT_LEN)
            return ERR_OVERFLOW;
        memcpy(req.compat[i], compat[i], len);
    }

    Handle devsvc;
    TRY(ServiceFind(DEVICE_SERVICE, TIMEOUT_INFINITE, &devsvc));
    DeviceGetReply rep;
    CallSpec call = {.req = &req,
                     .req_len = sizeof(req),
                     .rep = &rep,
                     .rep_size = sizeof(rep),
                     .take = &dev->handle};
    Err rc = CallWith(devsvc, &call);
    HandleDrop(&devsvc);
    if (rc == ZUZU_OK)
        dev->index = rep.index;
    return rc;
}

Err DeviceOpenNth(Device *dev, const char *const *compat, uint32_t count, uint32_t nth)
{
    *dev = (Device){.handle = HANDLE_NONE, .irq_event = HANDLE_NONE};
    TRY(Get(dev, compat, count, nth));
    void *regs = MemMap(dev->handle, 0, PROT_RW);
    if (PtrIsErr(regs)) {
        HandleDrop(&dev->handle);
        return (Err)(intptr_t)regs;
    }
    dev->regs = regs;
    return ZUZU_OK;
}

Err DeviceOpen(Device *dev, const char *const *compat, uint32_t count)
{
    return DeviceOpenNth(dev, compat, count, 0);
}

/**
 * @brief Loop callback: the device interrupted.
 *
 * @param[in] ctx The device.
 */
static void OnIrq(void *ctx)
{
    Device *dev = ctx;
    dev->on_irq(dev, dev->irq_ctx);
    IrqRearm(dev->handle);
}

Err DeviceOnIrq(Device *dev, Loop *loop, DeviceIrqFn fn, void *ctx)
{
    dev->on_irq = fn;
    dev->irq_ctx = ctx;
    return LoopAdd(loop, EVENT_IRQ, dev->handle, OnIrq, dev, NULL);
}

Err DeviceWaitIrq(Device *dev, Duration timeout)
{
    if (dev->irq_event < 0) {
        TRY(EventNew(&dev->irq_event));
        Err rc = BindIrq(dev->irq_event, dev->handle, IRQ_BIT);
        if (rc != ZUZU_OK) {
            HandleDrop(&dev->irq_event);
            return rc;
        }
    }
    return WaitOnEvent(dev->irq_event, timeout, 1u << IRQ_BIT, false).status;
}

Err DeviceRearm(Device *dev) { return IrqRearm(dev->handle); }

Err DmaBufCreate(DmaBuf *buf, Device *dev, size_t size, DmaDir dir, bool cached)
{
    *buf = (DmaBuf){.shm.mem = HANDLE_NONE, .dev = dev};
    TRY(ShmAlloc(&buf->shm, size, MEM_CONTIG | (cached ? 0 : MEM_UNCACHED)));
    DmaMapResult map = DmaMap(dev->handle, buf->shm.mem, 0, buf->shm.size, dir);
    if (map.status != ZUZU_OK) {
        ShmFree(&buf->shm);
        return map.status;
    }
    buf->bus = map.bus_addr;
    buf->id = map.id;
    return ZUZU_OK;
}

/**
 * @brief Adopts one mapping if it fits.
 *
 * @param[in,out] buf  Buffer; receives the memory. Its @c dev is set.
 * @param[in]     id   The mapping.
 * @param[in]     size Least size in bytes.
 * @param[in]     dir  Direction it must have.
 * @return true if @p buf now holds it.
 */
static bool AdoptOne(DmaBuf *buf, uint32_t id, size_t size, DmaDir dir)
{
    Handle dev = buf->dev->handle;
    SvcResult len = HandleQueryAt(dev, QUERY_DMA_LEN, id);
    SvcResult way = HandleQueryAt(dev, QUERY_DMA_DIR, id);
    SvcResult bus = HandleQueryAt(dev, QUERY_DMA_BUS, id);
    if (len.r0 != ZUZU_OK || way.r0 != ZUZU_OK || bus.r0 != ZUZU_OK || (size_t)len.r1 < size ||
        (DmaDir)way.r1 != dir)
        return false;
    Handle mem = DmaAdopt(dev, id);
    if (mem < 0)
        return false;
    if (ShmMap(&buf->shm, mem, PROT_READ | PROT_WRITE) != ZUZU_OK) {
        HandleClose(mem);
        return false;
    }
    buf->bus = (uintptr_t)bus.r1;
    buf->id = id;
    return true;
}

Err DmaBufAdopt(DmaBuf *buf, Device *dev, size_t size, DmaDir dir)
{
    *buf = (DmaBuf){.shm.mem = HANDLE_NONE, .dev = dev};
    uint32_t index = 0;
    for (;;) {
        SvcResult id = HandleQueryAt(dev->handle, QUERY_DMA_ID, index);
        if (id.r0 != ZUZU_OK)
            break;
        /* Unmapping shifts the list, so the same index then names the next mapping. */
        if ((!buf->shm.ptr && AdoptOne(buf, (uint32_t)id.r1, size, dir)) ||
            DmaUnmap(dev->handle, (uint32_t)id.r1) != ZUZU_OK)
            index++;
    }
    return buf->shm.ptr ? ZUZU_OK : ERR_NOENT;
}

/**
 * @brief Syncs part of a buffer.
 *
 * @param[in] buf    Buffer.
 * @param[in] offset First byte.
 * @param[in] len    Number of bytes.
 * @param[in] op     Which way.
 * @return ZUZU_OK, or an error code.
 */
static Err Sync(const DmaBuf *buf, size_t offset, size_t len, DmaSyncOp op)
{
    if (offset > buf->shm.size || len > buf->shm.size - offset)
        return ERR_BADARG;
    return DmaSync(buf->dev->handle, buf->bus + offset, len, op);
}

Err DmaBufToDevice(const DmaBuf *buf, size_t offset, size_t len)
{
    return Sync(buf, offset, len, DMA_SYNC_FOR_DEVICE);
}

Err DmaBufToCpu(const DmaBuf *buf, size_t offset, size_t len)
{
    return Sync(buf, offset, len, DMA_SYNC_FOR_CPU);
}

void DmaBufFree(DmaBuf *buf)
{
    if (buf->shm.ptr)
        DmaUnmap(buf->dev->handle, buf->id);
    ShmFree(&buf->shm);
    *buf = (DmaBuf){.shm.mem = HANDLE_NONE};
}
