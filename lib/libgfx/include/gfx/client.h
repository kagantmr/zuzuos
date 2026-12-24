/**
 * @file
 * @brief Client side of gfxsvc, for programs that draw on the whole screen.
 */

#ifndef GFX_CLIENT_H
#define GFX_CLIENT_H

#include <gfx/input.h>
#include <msg/client.h>
#include <proto/gfx.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A virtual terminal. A zeroed GfxConn is closed. */
typedef struct {
    Conn conn;    /**< The session. */
    GfxShm *shm;  /**< Its page. */
    GfxInfo info; /**< The display, and this VT's number. */
    Shm fb;       /**< The framebuffer; draw only while the VT is active. */
} GfxConn;

/** @brief How to open a virtual terminal. */
typedef struct {
    Duration timeout; /**< Longest wait for a display in milliseconds. */
    Loop *loop;       /**< Loop to run @c on_bell on. */
    LoopFn on_bell;   /**< Called when GetDisplayEvents() may return something. */
    void *ctx;        /**< Its argument. */
} GfxSpec;

/**
 * @brief Opens a virtual terminal.
 *
 * @param[out] c    Receives it.
 * @param[in]  spec How to open it.
 * @return ZUZU_OK, ERR_NOENT if no display appeared in time, ERR_BUSY if all VTs are taken, or
 *         another error code.
 */
Err OpenDisplay(GfxConn *c, const GfxSpec *spec);

/**
 * @brief Takes the events raised since the last call.
 *
 * @param[in] c Virtual terminal.
 * @return GFX_EVT_* bits.
 */
uint32_t GetDisplayEvents(const GfxConn *c);

/**
 * @brief Reads input for this VT.
 *
 * @param[in]  c   Virtual terminal.
 * @param[out] out Receives up to @p max events.
 * @param[in]  max Room in @p out.
 * @return The number of events read.
 */
uint32_t ReadDisplayInput(const GfxConn *c, InputEvent *out, uint32_t max);

/**
 * @brief Shows another image from the next frame on.
 *
 * @param[in] c     Virtual terminal.
 * @param[in] image Image to show.
 * @return ZUZU_OK, ERR_BUSY if a flip is pending or this VT is not active, or another error code.
 */
Err FlipDisplay(const GfxConn *c, uint32_t image);

/**
 * @brief Turns GFX_EVT_VSYNC on or off.
 *
 * @param[in] c  Virtual terminal.
 * @param[in] on Whether to raise it.
 * @return ZUZU_OK, ERR_BUSY if this VT is not active, or another error code.
 */
Err SetDisplayVsync(const GfxConn *c, bool on);

/**
 * @brief Answers GFX_EVT_DEACTIVATE once drawing has stopped.
 *
 * @param[in] c Virtual terminal.
 * @return ZUZU_OK, or an error code.
 */
Err AckDisplayDeactivate(const GfxConn *c);

/**
 * @brief Closes a virtual terminal. Safe on a closed one.
 *
 * @param[in,out] c Virtual terminal.
 */
void CloseDisplay(GfxConn *c);

/**
 * @brief Reads the display's geometry and the number of the active VT, without opening one.
 *
 * @param[out] info Receives it.
 * @return ZUZU_OK, ERR_NOENT if there is no display, or another error code.
 */
Err GetDisplayInfo(GfxInfo *info);

/**
 * @brief Makes a VT active. The switch may finish after the call returns.
 *
 * @param[in] vt Number of the VT.
 * @return ZUZU_OK, ERR_NOENT if nobody has that VT, ERR_BUSY during another switch, or another
 *         error code.
 */
Err SwitchDisplay(uint32_t vt);

#ifdef __cplusplus
}
#endif

#endif /* GFX_CLIENT_H */
