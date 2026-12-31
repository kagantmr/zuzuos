/**
 * @file
 * @brief The service side of a block device driver.
 */

#ifndef BLOCK_SERVER_H
#define BLOCK_SERVER_H

#include <msg/server.h>
#include <proto/block.h>
#include <stdbool.h>
#include <stdint.h>
#include <zuzu/shm.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Moves blocks between the device and the start of the transfer buffer.
 *
 * @param[in] ctx   Pointer from the spec.
 * @param[in] write True to write to the device.
 * @param[in] lba   First block.
 * @param[in] count Number of blocks; at least 1, and they fit in the buffer.
 * @return ZUZU_OK, or an error code.
 */
typedef Err (*BlockFn)(void *ctx, bool write, uint32_t lba, uint32_t count);

/** @brief What a block driver provides. */
typedef struct {
    const char *name;     /**< Name to register. */
    Shm buf;              /**< Transfer buffer; stays the driver's. */
    uint32_t block_count; /**< Blocks on the device, or 0 if unknown. */
    BlockFn transfer;     /**< Does one transfer and returns when it is finished. */
    void *ctx;            /**< Its argument. */
} BlockSpec;

/** @brief A running block service. */
typedef struct {
    Server server;  /**< The server under it. */
    BlockSpec spec; /**< What it serves. */
} BlockServer;

/**
 * @brief Serves a block device. Call it once the hardware is ready.
 *
 * @param[out] bs   Service to start; must stay valid while the loop runs.
 * @param[in]  loop Loop to run on.
 * @param[in]  spec What to serve; copied.
 * @return As StartServer().
 */
Err StartBlockServer(BlockServer *bs, Loop *loop, const BlockSpec *spec);

#ifdef __cplusplus
}
#endif

#endif /* BLOCK_SERVER_H */
