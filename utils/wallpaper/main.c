#include <img/image.h>
#include <img/wallpaper.h>
#include <stdio.h>
#include <string.h>
#include <zuzu/zuzu.h>

#define CONNECT_WAIT_MS 2000

static void List(FsdConn *fs)
{
    char now[WALLPAPER_NAME_MAX];
    GetSavedWallpaper(fs, now, sizeof(now));
    const char *name;
    for (uint32_t i = 0; (name = GetWallpaperName(i)) != NULL; i++)
        printf("%c %s\n", strcmp(name, now) == 0 ? '*' : ' ', name);
    FsdDirEntry ent;
    uint32_t got = 0;
    for (uint32_t i = 0;
         ReadDirectory(fs, WALLPAPER_DIR, i, &ent, 1, &got) == ZUZU_OK && got == 1; i++) {
        char path[WALLPAPER_NAME_MAX + 32];
        snprintf(path, sizeof(path), WALLPAPER_DIR "/%s", ent.name);
        if (IsImageName(ent.name))
            printf("%c %s\n", strcmp(path, now) == 0 ? '*' : ' ', path);
    }
    if (now[0] == '/' && strncmp(now, WALLPAPER_DIR "/", sizeof(WALLPAPER_DIR)) != 0)
        printf("* %s\n", now);
}

int main(int argc, char **argv)
{
    if (argc > 2) {
        printf("usage: wallpaper [<name> | <picture's full path> | load]\n");
        return 2;
    }
    FsdConn fs = {0};
    Err rc = ConnectFs(&fs, FSD_SHM_DEFAULT);
    if (rc != ZUZU_OK) {
        printf("wallpaper: no file system: %s\n", StrToError(rc));
        return 1;
    }
    if (argc == 1) {
        List(&fs);
        return 0;
    }
    WinConn conn;
    rc = ConnectWm(&conn, CONNECT_WAIT_MS);
    if (rc != ZUZU_OK) {
        printf("wallpaper: no window manager: %s\n", StrToError(rc));
        return 1;
    }
    char name[WALLPAPER_NAME_MAX];
    bool load = strcmp(argv[1], "load") == 0;
    if (load) {
        GetSavedWallpaper(&fs, name, sizeof(name));
    } else if (strlen(argv[1]) < sizeof(name)) {
        strcpy(name, argv[1]);
    } else {
        printf("wallpaper: the path is too long\n");
        return 1;
    }
    rc = ShowWallpaper(&conn, &fs, name);
    if (rc == ZUZU_OK && !load)
        rc = SaveWallpaper(&fs, name);
    if (rc != ZUZU_OK) {
        printf("wallpaper: %s: %s\n", name, StrToError(rc));
        return 1;
    }
    return 0;
}
