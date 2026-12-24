/**
 * @file
 * @brief Device drivers.
 */

#include <dev/devm.h>
#include <driver/device.h>
#include <zuzu/service.h>
#include <zuzu/zuzu.h>

/** @brief Name of the device service. */
#define DEVSVC "/svc/devsvc"

/** @brief Bit DeviceWaitIrq() waits for. */
#define IRQ_BIT 0u

/**
 * @brief Maps the registers of a device devsvc answered with.
 *
 * @param[in,out] dev Receives the registers and the handle.
 * @param[in]     h   The device handle, or an error code.
 * @return ZUZU_OK, or an error code.
 */
static Err MapRegs(Device *dev, Handle h)
{
    if (h < 0)
        return (Err)h;
    void *regs = MemMap(h, 0, PROT_RW);
    if (PtrIsErr(regs)) {
        HandleClose(h);
        return (Err)(intptr_t)regs;
    }
    dev->regs = regs;
    dev->handle = h;
    return ZUZU_OK;
}

Err DeviceOpen(Device *dev, const char *const *compat, uint32_t count)
{
    *dev = (Device){.handle = HANDLE_NONE, .irq_event = HANDLE_NONE};
    Handle devsvc = WaitForService(DEVSVC);
    Handle h = RequestDevice(devsvc, compat, count, &dev->index);
    HandleDrop(&devsvc);
    return MapRegs(dev, h);
}

Err DeviceOpenNth(Device *dev, const char *const *compat, uint32_t count, uint32_t nth)
{
    *dev = (Device){.handle = HANDLE_NONE, .irq_event = HANDLE_NONE};
    Handle devsvc = WaitForService(DEVSVC);
    Handle h = RequestDeviceNth(devsvc, compat, count, nth, &dev->index);
    HandleDrop(&devsvc);
    return MapRegs(dev, h);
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
