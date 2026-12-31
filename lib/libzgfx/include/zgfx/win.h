/**
 * @file
 * @brief Client side of the window manager protocol (proto/wm.h).
 *
 * ConnectWm() finds wm; CreateWindow() opens a window. Draw into Win.px (RGB565, Win.width pixels
 * per row), then call DamageWindow() for the area that changed. wm signals the window's event when
 * input arrives, a frame is shown or the user closes it; GetWindowEvents() tells which.
 */

#ifndef ZGFX_WIN_H
#define ZGFX_WIN_H

#ifdef __cplusplus
extern "C" {
#endif

#include <msg/client.h>
#include <proto/wm.h>
#include <stdbool.h>
#include <stdint.h>
#include <zuzu/types.h>

/** @brief wm, for CreateWindow() and the calls that are not about one window. */
typedef struct {
    Handle port;       /**< wm's service port. */
    uint32_t screen_w; /**< Screen width in pixels. */
    uint32_t screen_h; /**< Screen height in pixels. */
} WinConn;

/** @brief Where and how CreateWindow() opens a window. */
typedef struct {
    uint32_t width;    /**< Surface width in pixels. */
    uint32_t height;   /**< Surface height in pixels. */
    uint32_t layer;    /**< A WM_LAYER_* value. */
    int32_t x;         /**< Desktop and panel layers: left edge on screen. */
    int32_t y;         /**< Desktop and panel layers: top edge on screen. */
    const char *title; /**< Window title. */
    bool alpha;        /**< Give the window an alpha plane. */
} WinSpec;

/** @brief An open window. A zeroed Win is closed. */
typedef struct {
    Conn conn;       /**< Its session. */
    WmShm *shm;      /**< Its page. */
    Handle event;    /**< Event wm signals; the caller's. */
    uint32_t bits;   /**< Bits it signals. */
    uint32_t id;     /**< wm's id for the window. */
    uint32_t width;  /**< Width in pixels. */
    uint32_t height; /**< Height in pixels. */
    uint16_t *px;    /**< width * height RGB565 pixels. */
    uint8_t *alpha;  /**< width * height opacities, or NULL without an alpha plane. */
} Win;

/**
 * @brief Connects to wm, waiting up to @p wait_ms for it to appear.
 *
 * @param[out] conn    Filled in on success.
 * @param[in]  wait_ms How long to keep looking for /svc/wm.
 * @return ZUZU_OK, ERR_NOENT if wm never appeared, or an error from the request.
 */
Err ConnectWm(WinConn *conn, uint32_t wait_ms);

/**
 * @brief Opens a window.
 *
 * @param[in]  conn  Connection from ConnectWm().
 * @param[in]  spec  Size, layer, position and title.
 * @param[in]  event Event wm signals when GetWindowEvents() may return something.
 * @param[in]  bits  Bits it signals on @p event.
 * @param[out] win   Filled in on success.
 * @return ZUZU_OK, ERR_BUSY if there are too many windows, or another error code.
 */
Err CreateWindow(const WinConn *conn, const WinSpec *spec, Handle event, uint32_t bits, Win *win);

/**
 * @brief Takes the events raised since the last call.
 *
 * @param[in] win The window.
 * @return WM_EVT_* bits.
 */
uint32_t GetWindowEvents(const Win *win);

/**
 * @brief Tells wm an area of the surface changed.
 *
 * @param[in] win    The window.
 * @param[in] x      Left edge of the area.
 * @param[in] y      Top edge of the area.
 * @param[in] width  Width of the area.
 * @param[in] height Height of the area.
 * @return ZUZU_OK or an error.
 */
Err DamageWindow(const Win *win, int32_t x, int32_t y, uint32_t width, uint32_t height);

/**
 * @brief Like DamageWindow(), and waits until the area is on the screen. Leaves other events
 * pending.
 *
 * @param[in] win     The window.
 * @param[in] x       Left edge of the area.
 * @param[in] y       Top edge of the area.
 * @param[in] width   Width of the area.
 * @param[in] height  Height of the area.
 * @param[in] timeout Longest wait in milliseconds.
 * @return ZUZU_OK, ERR_TIMEOUT, or another error code.
 */
Err PresentWindow(const Win *win, int32_t x, int32_t y, uint32_t width, uint32_t height,
                  Duration timeout);

/**
 * @brief Renames a window.
 *
 * @param[in] win   The window.
 * @param[in] title New title.
 * @return ZUZU_OK or an error.
 */
Err SetWindowTitle(const Win *win, const char *title);

/**
 * @brief Closes a window and frees its surface.
 *
 * @param[in,out] win The window; cleared afterwards.
 */
void CloseWindow(Win *win);

/**
 * @brief Reads input events waiting for a window.
 *
 * @param[in]  win The window.
 * @param[out] out Where to put the events.
 * @param[in]  max Room in @p out.
 * @return Events read.
 */
uint32_t ReadWindowInput(const Win *win, InputEvent *out, uint32_t max);

/**
 * @brief Lists every window.
 *
 * @param[in]  conn Connection from ConnectWm().
 * @param[out] out  The list.
 * @return ZUZU_OK or an error.
 */
Err ListWindows(const WinConn *conn, WmList *out);

/**
 * @brief Raises and focuses any window, restoring it if minimised.
 *
 * @param[in] conn Connection from ConnectWm().
 * @param[in] id   The window.
 * @return ZUZU_OK or an error.
 */
Err FocusWindow(const WinConn *conn, uint32_t id);

/**
 * @brief Minimises any window.
 *
 * @param[in] conn Connection from ConnectWm().
 * @param[in] id   The window.
 * @return ZUZU_OK or an error.
 */
Err MinimizeWindow(const WinConn *conn, uint32_t id);

/**
 * @brief Shows a line of text under the boot splash.
 *
 * @param[in] conn Connection from ConnectWm().
 * @param[in] text The line; longer than WM_TEXT_MAX - 1 is cut.
 * @return ZUZU_OK or an error.
 */
Err SetBootStatus(const WinConn *conn, const char *text);

/**
 * @brief Ends the boot splash and shows the desktop.
 *
 * @param[in] conn Connection from ConnectWm().
 * @return ZUZU_OK or an error.
 */
Err FinishBoot(const WinConn *conn);

/**
 * @brief Reads the current theme.
 *
 * @param[in]  conn  Connection from ConnectWm().
 * @param[out] theme The theme.
 * @return ZUZU_OK or an error.
 */
Err GetWmTheme(const WinConn *conn, Theme *theme);

/**
 * @brief Switches every window to a built-in theme.
 *
 * @param[in] conn Connection from ConnectWm().
 * @param[in] name Theme name, as FindTheme() takes it.
 * @return ZUZU_OK, or ERR_NOENT if there is no such theme.
 */
Err SetWmTheme(const WinConn *conn, const char *name);

/**
 * @brief Shows one of the wallpapers wm draws itself.
 *
 * @param[in] conn Connection from ConnectWm().
 * @param[in] kind A WM_WALLPAPER_* value other than WM_WALLPAPER_IMAGE.
 * @return ZUZU_OK or an error.
 */
Err SetWmWallpaper(const WinConn *conn, uint32_t kind);

/**
 * @brief Shows a picture as the wallpaper, centred.
 *
 * @param[in] conn   Connection from ConnectWm().
 * @param[in] px     Memory with width * height RGB565 pixels; wm keeps its own handle to it.
 * @param[in] width  Width in pixels, at most the screen's.
 * @param[in] height Height in pixels, at most the screen's.
 * @return ZUZU_OK or an error.
 */
Err SetWmWallpaperImage(const WinConn *conn, const Shm *px, uint32_t width, uint32_t height);

/**
 * @brief Puts text on the clipboard, replacing what was there.
 *
 * @param[in] conn Connection from ConnectWm().
 * @param[in] text The text, UTF-8.
 * @param[in] len  Its length in bytes, 1 to WM_CLIPBOARD_MAX.
 * @return ZUZU_OK, ERR_BADARG if it is empty or too long, or another error code.
 */
Err SetClipboard(const WinConn *conn, const char *text, size_t len);

/** @brief The clipboard's text, as GetClipboard() returns it. */
typedef struct {
    Shm shm;          /**< Memory the text is in. */
    const char *text; /**< The text; not NUL-terminated. */
    size_t len;       /**< Its length in bytes. */
} ClipboardText;

/**
 * @brief Reads the clipboard.
 *
 * @param[in]  conn Connection from ConnectWm().
 * @param[out] out  Receives the text; free it with FreeClipboard().
 * @return ZUZU_OK, ERR_NOENT if the clipboard is empty, or another error code; @p out is empty on
 *         failure.
 */
Err GetClipboard(const WinConn *conn, ClipboardText *out);

/**
 * @brief Frees the text from GetClipboard(). Safe on an empty one.
 *
 * @param[in,out] clip The text; empty afterwards.
 */
void FreeClipboard(ClipboardText *clip);

#ifdef __cplusplus
}
#endif

#endif /* ZGFX_WIN_H */
