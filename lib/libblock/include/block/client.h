/**
 * @file
 * @brief Using a block device.
 */

#ifndef BLOCK_CLIENT_H
#define BLOCK_CLIENT_H

#include <proto/block.h>
#include <stdint.h>
#include <zuzu/shm.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief An open block device. */
typedef struct {
    Handle port;          /**< The driver's port. */
    Shm buf;              /**< Transfer buffer, shared with the driver. */
    uint32_t block_count; /**< Blocks on the device, or 0 if unknown. */
} BlockDev;

/**
 * @brief Finds a block device and maps its transfer buffer.
 *
 * @param[out] dev     Receives the device.
 * @param[in]  name    Its name, such as BLOCK_SD_CARD.
 * @param[in]  timeout How long to wait for the driver, in milliseconds.
 * @return ZUZU_OK, ERR_NOENT if no driver came, or another error code.
 */
Err OpenBlockDevice(BlockDev *dev, const char *name, Duration timeout);

/**
 * @brief Reads blocks to the start of the transfer buffer.
 *
 * @param[in] dev   Device.
 * @param[in] lba   First block.
 * @param[in] count Number of blocks; they must fit in the buffer.
 * @return ZUZU_OK, or an error code.
 */
Err ReadBlocks(const BlockDev *dev, uint32_t lba, uint32_t count);

/**
 * @brief Writes blocks from the start of the transfer buffer.
 *
 * @param[in] dev   Device.
 * @param[in] lba   First block.
 * @param[in] count Number of blocks; they must fit in the buffer.
 * @return ZUZU_OK, or an error code.
 */
Err WriteBlocks(const BlockDev *dev, uint32_t lba, uint32_t count);

/**
 * @brief Unmaps the buffer and closes the port.
 *
 * @param[in,out] dev Device.
 */
void CloseBlockDevice(BlockDev *dev);

#ifdef __cplusplus
}
#endif

#endif /* BLOCK_CLIENT_H */
