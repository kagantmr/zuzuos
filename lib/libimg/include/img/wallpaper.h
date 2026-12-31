/**
 * @file
 * @brief Choosing the desktop's wallpaper: one of wm's own by name, or a picture file by path.
 */

#ifndef IMG_WALLPAPER_H
#define IMG_WALLPAPER_H

#include <fs/fsd_client.h>
#include <stddef.h>
#include <zgfx/win.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief File that keeps the chosen wallpaper across boots. */
#define WALLPAPER_SETTING_PATH "/settings/wallpaper"
/** @brief Folder of the pictures zuzuOS comes with. */
#define WALLPAPER_DIR "/system/wallpapers"
/** @brief Longest wallpaper name or path, with its NUL. */
#define WALLPAPER_NAME_MAX 256u

/**
 * @brief The name of a wallpaper wm draws itself.
 *
 * @param[in] index From 0; 0 is the default.
 * @return The name, or NULL past the last one.
 */
const char *GetWallpaperName(uint32_t index);

/**
 * @brief Shows a wallpaper.
 *
 * @param[in]     conn Connection to wm.
 * @param[in,out] fs   File system connection.
 * @param[in]     name A GetWallpaperName() name, or the path of a picture starting with '/'.
 * @return ZUZU_OK, ERR_NOENT if there is no such wallpaper, or an error from LoadImage() or wm.
 */
Err ShowWallpaper(const WinConn *conn, FsdConn *fs, const char *name);

/**
 * @brief Keeps a wallpaper for the next boot.
 *
 * @param[in,out] fs   File system connection.
 * @param[in]     name As ShowWallpaper() takes it.
 * @return ZUZU_OK, or an error code.
 */
Err SaveWallpaper(FsdConn *fs, const char *name);

/**
 * @brief Reads which wallpaper was kept.
 *
 * @param[in,out] fs   File system connection.
 * @param[out]    name Receives the name; the default's if none was kept.
 * @param[in]     size Size of @p name.
 */
void GetSavedWallpaper(FsdConn *fs, char *name, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* IMG_WALLPAPER_H */
