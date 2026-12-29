/**
 * @file
 * @brief Block device protocol, the same for every SD/MMC driver.
 *
 * Meant for one client at a time: block data goes through one buffer the driver owns.
 */

#ifndef PROTO_BLOCK_H
#define PROTO_BLOCK_H

#include <proto/msg.h>

/** @brief Name of the first SD card. */
#define BLOCK_SD_CARD "/dev/mmc0"

/** @brief Get the transfer buffer: ProtoRequest in, BlockOpenReply and the buffer out. */
#define BLOCK_OPEN PROTO_OP(PROTO_BLOCK, 1)
/** @brief Read blocks to the start of the buffer: BlockRequest in, ProtoReply out. */
#define BLOCK_READ PROTO_OP(PROTO_BLOCK, 2)
/** @brief Write blocks from the start of the buffer: BlockRequest in, ProtoReply out. */
#define BLOCK_WRITE PROTO_OP(PROTO_BLOCK, 3)

/** @brief Bytes per block. */
#define BLOCK_BYTES 512u

/** @brief A BLOCK_OPEN reply. */
typedef struct {
    Err status;           /**< ZUZU_OK, or an error code. */
    uint32_t buf_size;    /**< Size of the transfer buffer in bytes. */
    uint32_t block_size;  /**< Bytes per block. */
    uint32_t block_count; /**< Blocks on the device, or 0 if unknown. */
} BlockOpenReply;
PROTO_REPLY(BlockOpenReply);

/** @brief A BLOCK_READ or BLOCK_WRITE request. */
typedef struct {
    uint32_t op;    /**< BLOCK_READ or BLOCK_WRITE. */
    uint32_t lba;   /**< First block. */
    uint32_t count; /**< Number of blocks; they must fit in the buffer. */
} BlockRequest;
PROTO_REQUEST(BlockRequest);

#endif /* PROTO_BLOCK_H */
