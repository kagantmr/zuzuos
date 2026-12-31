/**
 * @file
 * @brief Display driver side of gfxsvc.
 */

#ifndef GFX_DRIVER_H
#define GFX_DRIVER_H

#include <msg/client.h>
#include <proto/gfxdrv.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A driver's session with gfxsvc. A zeroed GfxDrv is closed. */
typedef struct {
    Conn conn;      /**< The session. */
    GfxDrvShm *shm; /**< The page shared with gfxsvc. */
} GfxDrv;

/** @brief What a driver hands to gfxsvc. */
typedef struct {
    GfxMode mode;   /**< The display. */
    Handle fb;      /**< Its framebuffer; stays the driver's. HANDLE_NONE: the last driver's. */
    Loop *loop;     /**< Loop to run @c on_bell on. */
    LoopFn on_bell; /**< Called when gfxsvc has changed the page. */
    void *ctx;      /**< Its argument. */
} GfxDrvSpec;

/**
 * @brief Waits for gfxsvc and hands it the display.
 *
 * @param[out] drv  Receives the session.
 * @param[in]  spec The display.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_BUSY   There is a display already.
 * @retval ERR_BADARG No framebuffer was given and gfxsvc has none for this mode.
 */
Err OpenDisplayDriver(GfxDrv *drv, const GfxDrvSpec *spec);

/**
 * @brief Tells gfxsvc that the page changed.
 *
 * @param[in] drv Session.
 * @return ZUZU_OK, ERR_DEAD if gfxsvc is gone, or another error code.
 */
Err NotifyDisplayDriver(const GfxDrv *drv);

/**
 * @brief Takes the display away from gfxsvc. Safe on a closed session.
 *
 * @param[in,out] drv Session.
 */
void CloseDisplayDriver(GfxDrv *drv);

#ifdef __cplusplus
}
#endif

#endif /* GFX_DRIVER_H */
