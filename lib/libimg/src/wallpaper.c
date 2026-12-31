/**
 * @file
 * @brief Choosing the desktop's wallpaper.
 */

#include <img/image.h>
#include <img/wallpaper.h>
#include <string.h>

static const struct {
    const char *name;
    uint32_t kind;
} kBuiltIn[] = {
    {"logo", WM_WALLPAPER_LOGO},       {"plain", WM_WALLPAPER_PLAIN},
    {"dots", WM_WALLPAPER_DOTS},       {"weave", WM_WALLPAPER_WEAVE},
    {"bricks", WM_WALLPAPER_BRICKS},   {"diamonds", WM_WALLPAPER_DIAMONDS},
};

#define BUILT_IN (sizeof(kBuiltIn) / sizeof(kBuiltIn[0]))

const char *GetWallpaperName(uint32_t index)
{
    return index < BUILT_IN ? kBuiltIn[index].name : NULL;
}

Err ShowWallpaper(const WinConn *conn, FsdConn *fs, const char *name)
{
    for (size_t i = 0; i < BUILT_IN; i++) {
        if (strcmp(name, kBuiltIn[i].name) == 0)
            return SetWmWallpaper(conn, kBuiltIn[i].kind);
    }
    if (name[0] != '/')
        return ERR_NOENT;
    Image img;
    TRY(LoadImage(fs, name, &img));
    Shm px;
    Err rc = CreateSharedMemory(&px, (size_t)conn->screen_w * conn->screen_h * sizeof(uint16_t));
    if (rc == ZUZU_OK) {
        ImageView view = GetCoverView(&img, conn->screen_w, conn->screen_h);
        DrawImage(&img, &view, px.ptr, conn->screen_w, conn->screen_h);
        rc = SetWmWallpaperImage(conn, &px, conn->screen_w, conn->screen_h);
        FreeSharedMemory(&px);
    }
    FreeImage(&img);
    return rc;
}

Err SaveWallpaper(FsdConn *fs, const char *name)
{
    uint32_t fd;
    TRY(OpenFile(fs, WALLPAPER_SETTING_PATH, FSD_MODE_WRITE | FSD_MODE_CREATE_ALWAYS, &fd));
    uint32_t put = 0;
    Err rc = WriteFile(fs, fd, name, (uint32_t)strlen(name), &put);
    CloseFile(fs, fd);
    return rc;
}

void GetSavedWallpaper(FsdConn *fs, char *name, size_t size)
{
    uint32_t fd;
    uint32_t got = 0;
    if (OpenFile(fs, WALLPAPER_SETTING_PATH, FSD_MODE_READ, &fd) == ZUZU_OK) {
        if (ReadFile(fs, fd, name, (uint32_t)size - 1u, &got) != ZUZU_OK)
            got = 0;
        CloseFile(fs, fd);
    }
    while (got > 0 && (unsigned char)name[got - 1] <= ' ')
        got--;
    name[got] = '\0';
    if (got == 0)
        strncpy(name, kBuiltIn[0].name, size - 1u);
    name[size - 1u] = '\0';
}
