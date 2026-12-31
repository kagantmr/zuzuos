/**
 * @file
 * @brief The device service: handing devices to their drivers.
 */

#ifndef PROTO_DEVICE_H
#define PROTO_DEVICE_H

#include <proto/msg.h>

/** @brief Name of the device service. */
#define DEVICE_SERVICE "/svc/devsvc"
/** @brief Longest compatible string in bytes, with its NUL. */
#define DEVICE_COMPAT_LEN 64
/** @brief Most compatible strings in one request. */
#define DEVICE_COMPAT_MAX 7

/** @brief Ops of the device service. */
enum {
    /** @brief DeviceGetRequest -> DeviceGetReply with the device; ERR_NOENT if none matches. */
    DEVICE_GET = PROTO_OP(PROTO_DEVICE, 1),
};

/**
 * @brief Request of DEVICE_GET.
 *
 * Devices that match the first string come first, then those that match the second, and so on.
 */
typedef struct {
    uint32_t op;                                       /**< DEVICE_GET. */
    uint32_t nth;                                      /**< Matches to skip. */
    uint32_t count;                                    /**< Strings in @c compat. */
    char compat[DEVICE_COMPAT_MAX][DEVICE_COMPAT_LEN]; /**< Compatible strings, best first. */
} DeviceGetRequest;
PROTO_REQUEST(DeviceGetRequest);

/** @brief Reply to DEVICE_GET. */
typedef struct {
    Err status;     /**< ZUZU_OK, or an error code. */
    uint32_t index; /**< The device's index in the boot device list. */
} DeviceGetReply;
PROTO_REPLY(DeviceGetReply);

#endif /* PROTO_DEVICE_H */
