/**
 * @file
 * @brief Larger widgets that several zuzuOS programs share.
 */

#ifndef ZGFX_ZZ_WIDGETS_H
#define ZGFX_ZZ_WIDGETS_H

#include <zgfx/zz_theme.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Creates a row of tabs with a page under it, filling the parent.
 *
 * @param[in] parent Parent widget.
 * @return The tabs; add pages with AddZzTab().
 */
lv_obj_t *CreateZzTabs(lv_obj_t *parent);

/**
 * @brief Adds a tab. The first one added is the one shown.
 *
 * @param[in] tabs From CreateZzTabs().
 * @param[in] name Name on the tab.
 * @return The tab's page, to put widgets in.
 */
lv_obj_t *AddZzTab(lv_obj_t *tabs, const char *name);

/**
 * @brief Creates two lists, a region and its cities, that set the system time zone and save it.
 *
 * Only one can exist at a time in a program.
 *
 * @param[in] parent Parent widget.
 * @return The row of widgets.
 */
lv_obj_t *CreateZzZonePicker(lv_obj_t *parent);

/**
 * @brief Fades a widget in while it slides into place.
 *
 * @param[in] obj The widget, already laid out where it belongs.
 * @param[in] dx  Pixels to the right it starts from; negative for the left.
 * @param[in] dy  Pixels below it starts from.
 */
void EnterZz(lv_obj_t *obj, int32_t dx, int32_t dy);

/**
 * @brief Called when a theme was picked.
 *
 * @param[in] name The theme's name.
 * @param[in] rc   ZUZU_OK, or why it could not be used or saved.
 */
typedef void (*ZzThemePicked)(const char *name, Err rc);

/**
 * @brief Creates a grid of small previews that switch the theme and save the choice.
 *
 * @param[in] parent Parent widget.
 * @param[in] picked Called after each pick, or NULL.
 * @return The grid.
 */
lv_obj_t *CreateZzThemePicker(lv_obj_t *parent, ZzThemePicked picked);

/**
 * @brief Does what a dialog asked about.
 *
 * @param[in] text What the text field holds; NULL in a dialog without one.
 * @return NULL if it worked, which closes the dialog, or why it failed.
 */
typedef const char *(*ZzDialogFn)(const char *text);

/**
 * @brief Asks something over the window. Does nothing while another dialog is open.
 *
 * @param[in] title  Question.
 * @param[in] text   What the text field starts with, or NULL for no field.
 * @param[in] action Label of the button that goes ahead.
 * @param[in] fn     Called when it is pressed.
 */
void AskZz(const char *title, const char *text, const char *action, ZzDialogFn fn);

#ifdef __cplusplus
}
#endif

#endif /* ZGFX_ZZ_WIDGETS_H */
