/**
 * @file
 * @brief Network driver side of netd.
 */

#ifndef NET_NIC_H
#define NET_NIC_H

#include <msg/client.h>
#include <net/packetring.h>
#include <proto/net.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A driver's session with netd. A zeroed NicDrv is closed. */
typedef struct {
    Conn conn;               /**< The session. */
    NicShm *shm;             /**< Memory shared with netd; take frames to send from its tx ring. */
    char name[NIC_NAME_MAX]; /**< Name netd gave the interface. */
    uint32_t filter_seq;     /**< Filter last returned by GetNicFilter(). */
    bool pushed;             /**< Frames wait for FlushNicFrames(). */
} NicDrv;

/** @brief What a driver tells netd. Fields left zero are not used. */
typedef struct {
    const char *service;      /**< netd to attach to, or NULL for NET_SERVICE. */
    NicType type;             /**< Kind of interface. */
    uint64_t key;             /**< Tells the hardware apart; 0 uses the MAC address. */
    uint8_t mac[NIC_MAC_LEN]; /**< Hardware address. */
    bool link_down;           /**< There is no link yet; SetNicLink() reports it. */
    Loop *loop;               /**< Loop to run @c on_bell on. */
    LoopFn on_bell;           /**< Called when there may be frames to send or a new filter. */
    void *ctx;                /**< Its argument. */
} NicDrvSpec;

/**
 * @brief Waits for netd and gives it the interface.
 *
 * @param[out] drv  Receives the session.
 * @param[in]  spec The interface.
 * @return ZUZU_OK, or an error code.
 */
Err OpenNicDriver(NicDrv *drv, const NicDrvSpec *spec);

/**
 * @brief Copies a received frame to netd and counts it. Call FlushNicFrames() after the last one.
 *
 * @param[in] drv   Session.
 * @param[in] frame Frame bytes.
 * @param[in] len   Frame length.
 * @return ZUZU_OK, ERR_OVERFLOW if the frame is too long, or ERR_BUFFULL if netd is behind.
 */
Err PushNicFrame(NicDrv *drv, const void *frame, uint32_t len);

/**
 * @brief Tells netd about the frames pushed since the last flush, if there are any.
 *
 * @param[in] drv Session.
 */
void FlushNicFrames(NicDrv *drv);

/**
 * @brief Tells netd whether there is a link.
 *
 * @param[in] drv Session.
 * @param[in] up  There is.
 */
void SetNicLink(NicDrv *drv, bool up);

/**
 * @brief Fetches the receive filter if netd changed it.
 *
 * @param[in]  drv Session.
 * @param[out] out Receives the filter; its count is within bounds.
 * @return true if it is new.
 */
bool GetNicFilter(NicDrv *drv, NicFilter *out);

/**
 * @brief Takes the interface away from netd. Safe on a closed session.
 *
 * @param[in,out] drv Session.
 */
void CloseNicDriver(NicDrv *drv);

#ifdef __cplusplus
}
#endif

#endif /* NET_NIC_H */
