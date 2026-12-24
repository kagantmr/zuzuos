/**
 * @file
 * @brief Runs an LVGL program in a wm window (built into liblvgl, lib/lvgl/lv_win.c).
 *
 * OpenLvWin() connects to wm, opens one window, starts LVGL with a display that renders straight
 * into the window's surface, and adds a pointer and a keypad (the keypad feeds the default group).
 * RunLvWin() runs LVGL until the user closes the window. Event bits below
 * LVWIN_FIRST_USER_BIT belong to the window; a program may wait on bits from LVWIN_FIRST_USER_BIT
 * up with SetLvWinWakeHandler().
 */

#ifndef ZGFX_LV_WIN_H
#define ZGFX_LV_WIN_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <zuzu/types.h>
#include <zgfx/win.h>

/** @brief First event bit a program may use for its own wake-ups. */
#define LVWIN_FIRST_USER_BIT 8u

/** @brief Called from RunLvWin() when an event bit fires. */
typedef void (*LvWinWake)(void);

/**
 * @brief Connects to wm, opens a window and starts LVGL on it.
 *
 * A width or height of 0 means the screen's width or height; a negative y counts up from the
 * bottom of the screen.
 *
 * @param[in] spec Size, layer, position and title of the window.
 * @return ZUZU_OK or an error.
 */
Err OpenLvWin(const WinSpec *spec);

/**
 * @brief Calls @p fn from RunLvWin() whenever event bit @p bit fires.
 *
 * @param[in] bit Event bit, LVWIN_FIRST_USER_BIT to 31.
 * @param[in] fn  Function to call, or NULL to stop.
 */
void SetLvWinWakeHandler(uint32_t bit, LvWinWake fn);

/**
 * @brief Calls @p fn whenever wm reports the window list changed.
 *
 * @param[in] fn Function to call, or NULL to stop.
 */
void SetLvWinWindowsHandler(LvWinWake fn);

/**
 * @brief Calls @p fn after the program's widgets have switched to a new theme.
 *
 * @param[in] fn Function to call, or NULL to stop.
 */
void SetLvWinThemeHandler(LvWinWake fn);

/**
 * @brief Runs LVGL until the user closes the window, then closes it.
 */
void RunLvWin(void);

/** @brief Makes RunLvWin() close the window and return, as if the user had closed it. */
void QuitLvWin(void);

/** @brief The event the window and SetLvWinWakeHandler() bits are signalled on. @return The event.
 */
Handle GetLvWinEvent(void);

/** @brief The connection to wm. @return The connection. */
WinConn *GetLvWinConn(void);

/** @brief The open window. @return The window. */
Win *GetLvWinWindow(void);

#ifdef __cplusplus
}
#endif

#endif /* ZGFX_LV_WIN_H */
