/**
 * @file
 * @brief mboxdrv protocol: VideoCore firmware properties.
 */

#ifndef PROTO_MBOX_H
#define PROTO_MBOX_H

#include <proto/msg.h>

/** @brief Service name of mboxdrv. */
#define MBOX_SERVICE "/svc/mbox"

/** @brief Run one property tag: MboxRequest in, MboxReply out. */
#define MBOX_PROPERTY PROTO_OP(PROTO_MBOX, 1)

/** @brief Largest tag value buffer, in bytes. */
#define MBOX_VALUE_MAX 256u

/** @brief Property tag: board MAC address, 6 bytes in wire order. */
#define MBOX_TAG_GET_MAC 0x00010003u
/** @brief Property tag: board serial number, 8 bytes. */
#define MBOX_TAG_GET_SERIAL 0x00010004u
/** @brief Property tag: firmware revision, 4 bytes. */
#define MBOX_TAG_GET_FW_REV 0x00000001u
/** @brief Property tag: board revision, 4 bytes. */
#define MBOX_TAG_GET_BOARD_REV 0x00010002u

/** @brief An MBOX_PROPERTY request; send only the first @c req_len bytes of @c value. */
typedef struct {
    uint32_t op;                   /**< MBOX_PROPERTY. */
    uint32_t tag;                  /**< Property tag id. */
    uint32_t buf_len;              /**< Size of the tag's value buffer, at most MBOX_VALUE_MAX. */
    uint32_t req_len;              /**< Bytes of @c value for the firmware. */
    uint8_t value[MBOX_VALUE_MAX]; /**< Request value. */
} MboxRequest;
PROTO_REQUEST(MboxRequest);

/** @brief An MBOX_PROPERTY reply; only the bytes of @c value that are used are sent. */
typedef struct {
    Err status;        /**< ZUZU_OK, ERR_IO if the firmware refused, or another error. */
    uint32_t resp_len; /**< Length of the firmware's answer, which may be cut short. */
    uint8_t value[MBOX_VALUE_MAX]; /**< Response value. */
} MboxReply;
PROTO_REPLY(MboxReply);

#endif /* PROTO_MBOX_H */
