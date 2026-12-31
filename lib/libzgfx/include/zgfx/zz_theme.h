/**
 * @file
 * @brief The zuzu look for LVGL programs (built into liblvgl, lib/lvgl/zz_theme.c).
 *
 * OpenLvWin() starts it with wm's theme and RunLvWin() follows wm's theme changes, so a program
 * that styles itself through these helpers changes look with the rest of the desktop. Colours
 * a program sets itself from GetZzTheme() it sets again in its SetLvWinThemeHandler() callback.
 */

#ifndef ZGFX_ZZ_THEME_H
#define ZGFX_ZZ_THEME_H

#ifdef __cplusplus
extern "C" {
#endif

#define LV_CONF_INCLUDE_SIMPLE
#include "lvgl.h"

#include <stdbool.h>
#include <zgfx/theme.h>

/** @brief Styles a program can add to its widgets. */
typedef enum {
    ZZ_STYLE_DIM,     /**< Secondary text. */
    ZZ_STYLE_GOOD,    /**< Text in the theme's "good" colour. */
    ZZ_STYLE_BAD,     /**< Text in the theme's "bad" colour. */
    ZZ_STYLE_TASKBAR, /**< The panel's background. */
    ZZ_STYLE_POPUP,   /**< Something drawn over the window, such as a dialog. */
    ZZ_STYLE_COUNT,   /**< Number of styles. */
} ZzStyle;

/**
 * @brief Starts the theme on a display.
 *
 * @param[in] disp  The display.
 * @param[in] theme Colours and metrics to use; copied.
 */
void InitZzTheme(lv_display_t *disp, const Theme *theme);

/**
 * @brief Switches every widget to another theme.
 *
 * @param[in] theme The new theme; copied.
 */
void SetZzTheme(const Theme *theme);

/** @brief The theme in use. @return The theme. */
const Theme *GetZzTheme(void);

/**
 * @brief Adds one of the shared styles to a widget.
 *
 * @param[in] obj   The widget.
 * @param[in] style Which style.
 */
void AddZzStyle(lv_obj_t *obj, ZzStyle style);

/**
 * @brief Draws a widget as a sunken field: a well in the field colour with an inset edge.
 *
 * @param[in] obj The widget.
 */
void AddZzSunken(lv_obj_t *obj);

/**
 * @brief Shows a widget as a selection bar while it is LV_STATE_CHECKED or LV_STATE_PRESSED.
 *
 * @param[in] obj The widget, such as a row of a list.
 */
void AddZzSelectable(lv_obj_t *obj);

/**
 * @brief Prepares the active screen as a window's content area.
 *
 * @return The screen.
 */
lv_obj_t *CreateZzRoot(void);

/**
 * @brief Creates a captioned group box that lays its children out in a column.
 *
 * @param[in] parent Where to put it.
 * @param[in] title  Caption, or NULL for none.
 * @return The group.
 */
lv_obj_t *CreateZzGroup(lv_obj_t *parent, const char *title);

/**
 * @brief Creates a row with a caption on the left and a value on the right.
 *
 * @param[in] parent Where to put it.
 * @param[in] key    Caption.
 * @return The value label, for the program to fill in.
 */
lv_obj_t *CreateZzKeyValue(lv_obj_t *parent, const char *key);

/**
 * @brief The theme colour @p rgb as an LVGL colour.
 *
 * @param[in] rgb 0xRRGGBB.
 * @return The colour.
 */
static inline lv_color_t GetZzColor(uint32_t rgb) { return lv_color_hex(rgb); }

#ifdef __cplusplus
}
#endif

#endif /* ZGFX_ZZ_THEME_H */
