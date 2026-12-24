/**
 * @file
 * @brief GUI themes: the colours and metrics wm and LVGL programs draw with.
 *
 * Every theme has the same Windows 98 shape (raised bevels, gradient title bars, square
 * corners); themes differ in colour.
 *
 * wm owns the current theme; programs read it with GetWmTheme() and are told about a change by
 * WM_EVT_THEME. Colours are 0xRRGGBB.
 */

#ifndef ZGFX_THEME_H
#define ZGFX_THEME_H

#ifdef __cplusplus
extern "C" {
#endif

#include <proto/wm.h>
#include <stdint.h>
#include <zuzu/types.h>

/** @brief Number of built-in themes. @return The count. */
uint32_t GetThemeCount(void);

/**
 * @brief A built-in theme by position.
 *
 * @param[in] index 0 to GetThemeCount() - 1; 0 is the default.
 * @return The theme, or NULL past the end.
 */
const Theme *GetThemeAt(uint32_t index);

/**
 * @brief A built-in theme by name.
 *
 * @param[in] name Theme name.
 * @return The theme, or NULL if there is none by that name.
 */
const Theme *FindTheme(const char *name);

/** @brief File that keeps the chosen theme's name across boots. */
#define THEME_SETTING_PATH "/settings/theme"

/**
 * @brief Saves @p name as the theme to use at the next boot.
 *
 * @param[in] name Theme name.
 * @return ZUZU_OK, or an fsd error.
 */
Err SaveTheme(const char *name);

/**
 * @brief Reads the saved theme name.
 *
 * @param[out] name Receives the name, NUL-terminated; empty if none is saved.
 * @param[in]  size Size of @p name.
 * @return ZUZU_OK, or an fsd error.
 */
Err LoadSavedTheme(char *name, uint32_t size);

#ifdef __cplusplus
}
#endif

#endif /* ZGFX_THEME_H */
