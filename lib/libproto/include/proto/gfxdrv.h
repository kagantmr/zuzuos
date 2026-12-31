/**
 * @file
 * @brief gfxsvc protocol for display drivers.
 *
 * The driver opens a session (proto/session.h) with a GfxDrvShm page and both doorbells, and hands
 * over its framebuffer with SESSION_START. After that the two only talk through the page.
 */

#ifndef PROTO_GFXDRV_H
#define PROTO_GFXDRV_H

#include <proto/gfx.h>

/** @brief Service name for display drivers. */
#define GFXDRV_SERVICE "/svc/gfxdrv"

/**
 * @brief SESSION_START request; it comes with the framebuffer. A restarted driver that took over
 * the last one's framebuffer sends none, and gfxsvc keeps its clients.
 */
typedef struct {
    uint32_t op;  /**< SESSION_START. */
    GfxMode mode; /**< The display. */
} GfxDrvStartRequest;
PROTO_REQUEST(GfxDrvStartRequest);

/**
 * @brief The page a driver shares with gfxsvc. The side that writes a field rings the other.
 */
typedef struct {
    volatile uint32_t flip_index; /**< Written by gfxsvc: image to show next. */
    volatile uint32_t flip_seq;   /**< Written by gfxsvc after @c flip_index: counts flips. */
    volatile uint32_t vsync_on;   /**< Written by gfxsvc: non-zero while @c vsync_seq is wanted. */
    volatile uint32_t flip_ack;   /**< Written by the driver: @c flip_seq of the image shown. */
    volatile uint32_t vsync_seq;  /**< Written by the driver: counts frames. */
} GfxDrvShm;

#endif /* PROTO_GFXDRV_H */
