/**
 * @file
 * @brief The pages of Settings.
 */

#ifndef SETTINGS_SETTINGS_H
#define SETTINGS_SETTINGS_H

#include <zgfx/zz_theme.h>

/** @brief Theme and wallpaper. */
void BuildLook(lv_obj_t *page);

/** @brief Date, time and time zone. */
void BuildClock(lv_obj_t *page);

/** @brief The network address. */
void BuildNetwork(lv_obj_t *page);

#endif /* SETTINGS_SETTINGS_H */
