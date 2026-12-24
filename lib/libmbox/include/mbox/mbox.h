/**
 * @file
 * @brief VideoCore firmware properties, through mboxdrv.
 */

#ifndef MBOX_MBOX_H
#define MBOX_MBOX_H

#include <proto/mbox.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Runs one property tag.
 *
 * @param[in]     port     Port of MBOX_SERVICE.
 * @param[in]     tag      Property tag id.
 * @param[in,out] value    Request value in, response value out.
 * @param[in]     buf_len  Size of @p value, at most MBOX_VALUE_MAX.
 * @param[in]     req_len  Bytes of @p value to send.
 * @param[out]    resp_len Receives the response length; may be NULL.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_BADARG @p buf_len or @p req_len is too large.
 * @retval ERR_IO     The firmware rejected the tag.
 */
Err SendMboxProperty(Handle port, uint32_t tag, void *value, uint32_t buf_len, uint32_t req_len,
                     uint32_t *resp_len);

/**
 * @brief Asks the firmware for the board MAC address.
 *
 * @param[in]  port Port of MBOX_SERVICE.
 * @param[out] mac  Receives 6 bytes, first byte first on the wire.
 * @return ZUZU_OK, or an error from SendMboxProperty().
 */
Err GetMboxMac(Handle port, uint8_t mac[6]);

#ifdef __cplusplus
}
#endif

#endif /* MBOX_MBOX_H */
