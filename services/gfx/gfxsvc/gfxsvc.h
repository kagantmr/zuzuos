/**
 * @file
 * @brief State shared by gfxsvc's sources.
 */

#ifndef GFXSVC_H
#define GFXSVC_H

#include <gfx/input.h>
#include <msg/session.h>
#include <proto/gfxdrv.h>
#include <stdbool.h>

/** @brief No VT. */
#define NO_VT (-1)

/** @brief A client: one virtual terminal. VTs are counted from 0 in here. */
typedef struct {
    Session *session;  /**< Its session. */
    GfxShm *shm;       /**< Its page. */
    int vt;            /**< Its VT. */
    uint32_t image;    /**< Image it shows. */
    InputWriter input; /**< Its input ring. */
} Client;

/** @brief The client on each VT, or NULL. */
extern Client *g_vts[GFX_MAX_VTS];
/** @brief VT on screen, or NO_VT. */
extern int g_active;
/** @brief VT being switched to, or NO_VT. */
extern int g_switch_to;

/**
 * @brief The display's geometry.
 *
 * @return The mode, or NULL while there is no display.
 */
const GfxMode *DisplayMode(void);

/**
 * @brief Raises events for the client on a VT.
 *
 * @param[in] vt     VT; NO_VT and empty ones are ignored.
 * @param[in] events GFX_EVT_* bits.
 */
void ClientSignal(int vt, uint32_t events);

/**
 * @brief Starts switching to another VT.
 *
 * @param[in] vt VT to switch to.
 * @return ZUZU_OK, ERR_NOENT if nobody has that VT, or ERR_BUSY during another switch.
 */
Err StartSwitch(uint32_t vt);

/** @brief Tells the active client where the pointer is. */
void InputShowPointer(void);

/**
 * @brief Handles INPUT_PUSH.
 *
 * @param[in] r   The call.
 * @param[in] msg The request.
 * @return As an OpFn.
 */
Err OnInputPush(Request *r, const void *msg);

#endif /* GFXSVC_H */
