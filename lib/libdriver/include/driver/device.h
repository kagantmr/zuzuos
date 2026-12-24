/**
 * @file
 * @brief Device drivers: finding hardware, its registers, interrupts and DMA buffers.
 */

#ifndef DRIVER_DEVICE_H
#define DRIVER_DEVICE_H

#include <loop/loop.h>
#include <stddef.h>
#include <stdint.h>
#include <zuzu/shm.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Device Device;

/**
 * @brief Handles a device's interrupt.
 *
 * @param[in] dev The device.
 * @param[in] ctx Pointer given to SetDeviceIrqHandler().
 */
typedef void (*DeviceIrqFn)(Device *dev, void *ctx);

/** @brief A device in use by this driver. */
struct Device {
    volatile void *regs; /**< Its registers. */
    Handle handle;       /**< Its memory object. */
    uint32_t index;      /**< Its place in the boot device list. */
    Handle irq_event;    /**< Event for WaitDeviceIrq(), or HANDLE_NONE. */
    DeviceIrqFn on_irq;  /**< Interrupt handler, or NULL. */
    void *irq_ctx;       /**< Its argument. */
};

/**
 * @brief Finds a device by compatible string and maps its registers.
 *
 * @param[out] dev    Receives the device.
 * @param[in]  compat Compatible strings, most specific first.
 * @param[in]  count  Number of strings.
 * @return ZUZU_OK, ERR_NOENT if this board has no such device, or another error code.
 */
Err OpenDevice(Device *dev, const char *const *compat, uint32_t count);

/**
 * @brief Like OpenDevice(), for one of several devices of the same kind.
 *
 * @param[out] dev    Receives the device.
 * @param[in]  compat Compatible strings.
 * @param[in]  count  Number of strings.
 * @param[in]  nth    Matches to skip, in boot-list order; 0 for the first.
 * @return As OpenDevice().
 */
Err OpenNthDevice(Device *dev, const char *const *compat, uint32_t count, uint32_t nth);

/**
 * @brief Calls a function on every interrupt, and re-arms the line when it returns.
 *
 * @param[in] dev  The device.
 * @param[in] loop Loop to call it from.
 * @param[in] fn   Handler; it clears the interrupt at the device.
 * @param[in] ctx  Its argument.
 * @return ZUZU_OK, or an error code.
 */
Err SetDeviceIrqHandler(Device *dev, Loop *loop, DeviceIrqFn fn, void *ctx);

/**
 * @brief Waits for one interrupt in place, for a driver in the middle of a transfer.
 *
 * Use this or SetDeviceIrqHandler() on a device, not both. Call RearmDevice() once the interrupt is
 * cleared at the device.
 *
 * @param[in] dev     The device.
 * @param[in] timeout Longest wait in milliseconds.
 * @return ZUZU_OK, ERR_TIMEOUT, or another error code.
 */
Err WaitDeviceIrq(Device *dev, Duration timeout);

/**
 * @brief Lets the device interrupt again after WaitDeviceIrq().
 *
 * @param[in] dev The device.
 * @return ZUZU_OK, or an error code.
 */
Err RearmDevice(Device *dev);

/** @brief Memory a device reads or writes by DMA. */
typedef struct {
    Shm shm;       /**< The memory, physically contiguous. */
    uintptr_t bus; /**< Its address as the device sees it. */
    uint32_t id;   /**< The kernel's id for the DMA mapping. */
    Device *dev;   /**< Device it is mapped for. */
} DmaBuf;

/**
 * @brief Allocates memory and maps it for a device's DMA.
 *
 * @param[out] buf    Receives the memory.
 * @param[in]  dev    The device.
 * @param[in]  size   Bytes wanted, rounded up to whole pages.
 * @param[in]  dir    Which way data moves.
 * @param[in]  cached True for cached memory, which needs the DmaBufTo...() calls.
 * @return ZUZU_OK, or an error code.
 */
Err CreateDmaBuffer(DmaBuf *buf, Device *dev, size_t size, DmaDir dir, bool cached);

/**
 * @brief Takes over a DMA buffer that a previous run of this driver left mapped.
 *
 * DMA mappings belong to the device and outlive a driver that crashes. This keeps the first one
 * that fits and unmaps all others. Call it before the first CreateDmaBuffer().
 *
 * @param[out] buf  Receives the buffer.
 * @param[in]  dev  The device.
 * @param[in]  size Least size in bytes.
 * @param[in]  dir  Direction it must have been mapped with.
 * @return ZUZU_OK, ERR_NOENT if none fits, or another error code.
 */
Err AdoptDmaBuffer(DmaBuf *buf, Device *dev, size_t size, DmaDir dir);

/**
 * @brief Hands part of a cached buffer to the device, after the CPU wrote it.
 *
 * @param[in] buf    Buffer.
 * @param[in] offset First byte.
 * @param[in] len    Number of bytes.
 * @return ZUZU_OK, or an error code.
 */
Err SyncDmaBufferToDevice(const DmaBuf *buf, size_t offset, size_t len);

/**
 * @brief Hands part of a cached buffer to the CPU, after the device wrote it.
 *
 * @param[in] buf    Buffer.
 * @param[in] offset First byte.
 * @param[in] len    Number of bytes.
 * @return ZUZU_OK, or an error code.
 */
Err SyncDmaBufferToCpu(const DmaBuf *buf, size_t offset, size_t len);

/**
 * @brief Ends the DMA mapping and frees the memory. The device must no longer use it.
 *
 * @param[in,out] buf Buffer.
 */
void FreeDmaBuffer(DmaBuf *buf);

#ifdef __cplusplus
}
#endif

#endif /* DRIVER_DEVICE_H */
