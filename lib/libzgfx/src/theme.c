/**
 * @file
 * @brief The built-in GUI themes.
 */

#include <fs/fsd_client.h>
#include <string.h>
#include <zgfx/theme.h>

/** @brief Built-in themes; the first is the default. */
static const Theme k_themes[] = {
    {
        .name = "zuzu", /* The cat: grey fur, gold eyes. */
        .dark = 1,
        .shape = THEME_SHAPE_GLASS,
        .opacity = 214,
        .border = 4,
        .title_h = 26,
        .desktop = 0x1a1312,
        .desktop_end = 0x857c79,
        .desktop_text = 0xffffff,
        .face = 0x211c1c,
        .surface = 0x211c1c,
        .field = 0x000000,
        .text = 0xf6f2ee,
        .text_dim = 0xc2b9b3,
        .text_on_accent = 0x1c1204,
        .accent = 0xd9bb3e,
        .good = 0x9ccc65,
        .bad = 0xe8705e,
        .title = 0x8d8582,
        .title_end = 0x352c2b,
        .title_off = 0x4e4745,
        .title_off_end = 0x231c1b,
        .title_text = 0xffffff,
        .title_text_off = 0xb5aca7,
        .light = 0xd9d3ce,
        .shadow = 0x463e3c,
        .edge = 0x000000,
        .select = 0xe2c64c,
        .select_end = 0x9a7a16,
        .taskbar = 0x7a7270,
        .taskbar_end = 0x1c1514,
        .taskbar_text = 0xffffff,
    },
    {
        .name = "superbloom", /* Red silk, rose light, yellow blossom. */
        .dark = 1,
        .shape = THEME_SHAPE_GLASS,
        .opacity = 212,
        .border = 4,
        .title_h = 26,
        .desktop = 0x3a0a18,
        .desktop_end = 0xd8707f,
        .desktop_text = 0xffffff,
        .face = 0x2a0a14,
        .surface = 0x2a0a14,
        .field = 0x000000,
        .text = 0xfff4ee,
        .text_dim = 0xe2b8b4,
        .text_on_accent = 0x2a1400,
        .accent = 0xefe05a,
        .good = 0xb4d455,
        .bad = 0xff8a5c,
        .title = 0xc81e3a,
        .title_end = 0x5a0818,
        .title_off = 0x6a3040,
        .title_off_end = 0x2e0f1a,
        .title_text = 0xffffff,
        .title_text_off = 0xd0a4a4,
        .light = 0xf4b8bc,
        .shadow = 0x5a2430,
        .edge = 0x000000,
        .select = 0xf6ea6a,
        .select_end = 0xb89a18,
        .taskbar = 0xb8223c,
        .taskbar_end = 0x32060f,
        .taskbar_text = 0xffffff,
    },
    {
        .name = "jade-dust", /* Worn jade and pale stone. */
        .dark = 1,
        .shape = THEME_SHAPE_GLASS,
        .opacity = 212,
        .border = 4,
        .title_h = 26,
        .desktop = 0x10201a,
        .desktop_end = 0x9db8a0,
        .desktop_text = 0xffffff,
        .face = 0x18241f,
        .surface = 0x18241f,
        .field = 0x000000,
        .text = 0xf2f6ee,
        .text_dim = 0xb4c4b6,
        .text_on_accent = 0x0c1c12,
        .accent = 0x9ccfa6,
        .good = 0xa6d67a,
        .bad = 0xec7a66,
        .title = 0x6f9a82,
        .title_end = 0x21382d,
        .title_off = 0x44564c,
        .title_off_end = 0x1c2822,
        .title_text = 0xffffff,
        .title_text_off = 0xa8b6ac,
        .light = 0xd2e0d2,
        .shadow = 0x3a4c42,
        .edge = 0x000000,
        .select = 0xb4dcb4,
        .select_end = 0x4c8464,
        .taskbar = 0x5f8a72,
        .taskbar_end = 0x14241c,
        .taskbar_text = 0xffffff,
    },
    {
        .name = "dusk", /* Plum sky over an orange horizon. */
        .dark = 1,
        .shape = THEME_SHAPE_GLASS,
        .opacity = 212,
        .border = 4,
        .title_h = 26,
        .desktop = 0x1c1030,
        .desktop_end = 0xf0906a,
        .desktop_text = 0xffffff,
        .face = 0x211528,
        .surface = 0x211528,
        .field = 0x000000,
        .text = 0xfff2ec,
        .text_dim = 0xccb4c4,
        .text_on_accent = 0x2c1206,
        .accent = 0xffa466,
        .good = 0xb6d06a,
        .bad = 0xff6e6e,
        .title = 0x8a4c7c,
        .title_end = 0x34183c,
        .title_off = 0x54405a,
        .title_off_end = 0x261a2c,
        .title_text = 0xffffff,
        .title_text_off = 0xb8a2b6,
        .light = 0xf0c0b4,
        .shadow = 0x483450,
        .edge = 0x000000,
        .select = 0xffb87a,
        .select_end = 0xc2582e,
        .taskbar = 0x7c4470,
        .taskbar_end = 0x201028,
        .taskbar_text = 0xffffff,
    },
    {
        .name = "dust", /* Light: sand, linen and clay. */
        .dark = 0,
        .shape = THEME_SHAPE_GLASS,
        .opacity = 216,
        .border = 4,
        .title_h = 26,
        .desktop = 0x86694a,
        .desktop_end = 0xd6c2a2,
        .desktop_text = 0xffffff,
        .face = 0xe8dcc8,
        .surface = 0xe8dcc8,
        .field = 0xffffff,
        .text = 0x2e241a,
        .text_dim = 0x6a5a48,
        .text_on_accent = 0xffffff,
        .accent = 0xb4632e,
        .good = 0x4c7a2a,
        .bad = 0xb03a28,
        .title = 0xd8c2a0,
        .title_end = 0xa88a66,
        .title_off = 0xd6ccbc,
        .title_off_end = 0xb8ac9a,
        .title_text = 0x2e241a,
        .title_text_off = 0x6e6254,
        .light = 0x86705a,
        .shadow = 0xb0a08a,
        .edge = 0x4a3c2c,
        .select = 0xd08a50,
        .select_end = 0x9a4c1e,
        .taskbar = 0xd4be9e,
        .taskbar_end = 0x9c8060,
        .taskbar_text = 0x2e241a,
    },
    {
        .name = "night",
        .dark = 1,
        .border = 4,
        .title_h = 24,
        .opacity = 255,
        .desktop = 0x26251f,
        .desktop_text = 0xffffff,
        .face = 0x3c3c3c,
        .surface = 0x3c3c3c,
        .field = 0x1e1e1e,
        .text = 0xe8e6e0,
        .text_dim = 0xa8a49a,
        .text_on_accent = 0x000000,
        .accent = 0xf2b324,
        .good = 0x66bb6a,
        .bad = 0xef5350,
        .title = 0x6b3a00,
        .title_end = 0xc98a10,
        .title_off = 0x2a2a2a,
        .title_off_end = 0x505050,
        .title_text = 0xffffff,
        .title_text_off = 0x9a9a9a,
        .light = 0x6e6e6e,
        .shadow = 0x252525,
        .edge = 0x000000,
        .taskbar = 0x3c3c3c,
        .taskbar_text = 0xe8e6e0,
    },
    {
        .name = "classic",
        .dark = 0,
        .border = 4,
        .title_h = 24,
        .opacity = 255,
        .desktop = 0x5a5447,
        .desktop_text = 0xffffff,
        .face = 0xc0c0c0,
        .surface = 0xc0c0c0,
        .field = 0xffffff,
        .text = 0x000000,
        .text_dim = 0x404040,
        .text_on_accent = 0x000000,
        .accent = 0xf2b324,
        .good = 0x2e7d32,
        .bad = 0xb00000,
        .title = 0x8a4b00,
        .title_end = 0xe8a317,
        .title_off = 0x808080,
        .title_off_end = 0xb5b5b5,
        .title_text = 0xffffff,
        .title_text_off = 0xd4d0c8,
        .light = 0xffffff,
        .shadow = 0x808080,
        .edge = 0x000000,
        .taskbar = 0xc0c0c0,
        .taskbar_text = 0x000000,
    },
    {
        .name = "win98",
        .dark = 0,
        .border = 4,
        .title_h = 24,
        .opacity = 255,
        .desktop = 0x008080,
        .desktop_text = 0xffffff,
        .face = 0xc0c0c0,
        .surface = 0xc0c0c0,
        .field = 0xffffff,
        .text = 0x000000,
        .text_dim = 0x404040,
        .text_on_accent = 0xffffff,
        .accent = 0x000080,
        .good = 0x007f00,
        .bad = 0xb00000,
        .title = 0x000080,
        .title_end = 0x1084d0,
        .title_off = 0x808080,
        .title_off_end = 0xb5b5b5,
        .title_text = 0xffffff,
        .title_text_off = 0xd4d0c8,
        .light = 0xffffff,
        .shadow = 0x808080,
        .edge = 0x000000,
        .taskbar = 0xc0c0c0,
        .taskbar_text = 0x000000,
    },
};

uint32_t GetThemeCount(void) { return (uint32_t)(sizeof(k_themes) / sizeof(k_themes[0])); }

const Theme *GetThemeAt(uint32_t index)
{
    return index < GetThemeCount() ? &k_themes[index] : NULL;
}

const Theme *FindTheme(const char *name)
{
    for (uint32_t i = 0; i < GetThemeCount(); i++) {
        if (strcmp(k_themes[i].name, name) == 0)
            return &k_themes[i];
    }
    return NULL;
}

Err SaveTheme(const char *name)
{
    FsdConn fsd = {0};
    Err rc = ConnectFs(&fsd, FSD_SHM_DEFAULT);
    if (rc != ZUZU_OK)
        return rc;
    uint32_t fd;
    rc = OpenFile(&fsd, THEME_SETTING_PATH, FSD_MODE_WRITE | FSD_MODE_CREATE_ALWAYS, &fd);
    if (rc == ZUZU_OK) {
        uint32_t put = 0;
        rc = WriteFile(&fsd, fd, name, (uint32_t)strlen(name), &put);
        CloseFile(&fsd, fd);
    }
    DisconnectFs(&fsd);
    return rc;
}

Err LoadSavedTheme(char *name, uint32_t size)
{
    name[0] = '\0';
    if (size < 2)
        return ERR_BADARG;
    FsdConn fsd = {0};
    Err rc = ConnectFs(&fsd, FSD_SHM_DEFAULT);
    if (rc != ZUZU_OK)
        return rc;
    uint32_t fd;
    uint32_t got = 0;
    rc = OpenFile(&fsd, THEME_SETTING_PATH, FSD_MODE_READ, &fd);
    if (rc == ZUZU_OK) {
        rc = ReadFile(&fsd, fd, name, size - 1U, &got);
        CloseFile(&fsd, fd);
    }
    DisconnectFs(&fsd);
    name[rc == ZUZU_OK ? got : 0] = '\0';
    for (char *p = name; *p; p++) {
        if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
            *p = '\0';
            break;
        }
    }
    return rc;
}
