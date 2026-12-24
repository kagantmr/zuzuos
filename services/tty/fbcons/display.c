/**
 * @file
 * @brief fbcons's drawing: character cells on the framebuffer.
 */

#include "fbcons.h"
#include <string.h>
#include <util/font12x16.h>

static GfxConn g_gfx;
static uint8_t *g_fb;
static uint32_t g_cols;
static uint32_t g_rows;
static bool g_active;

static inline uint16_t *Pixel(uint32_t x, uint32_t y)
{
    return (uint16_t *)(g_fb + (y * g_gfx.info.mode.stride) + (x * 2U));
}

uint32_t DisplayCols(void) { return g_cols; }

uint32_t DisplayRows(void) { return g_rows; }

bool DisplayPrintable(uint8_t b) { return b >= FONT_FIRST_CHAR && b <= FONT_LAST_CHAR; }

void DisplayDrawCell(uint32_t col, uint32_t row, char ch, uint16_t fg, uint16_t bg)
{
    if (!g_active)
        return;
    uint32_t idx = (uint8_t)ch;
    if (!DisplayPrintable((uint8_t)idx))
        idx = ' ';
    const uint16_t *glyph = FONT12X16[idx - FONT_FIRST_CHAR];

    for (uint32_t gy = 0; gy < FONT_GLYPH_H; gy++) {
        uint16_t *dst = Pixel(col * FONT_GLYPH_W, (row * FONT_GLYPH_H) + gy);
        uint16_t bits = glyph[gy];
        for (uint32_t gx = 0; gx < FONT_GLYPH_W; gx++)
            dst[gx] = ((bits >> (FONT_GLYPH_W - 1U - gx)) & 1U) ? fg : bg;
    }
}

void DisplayClearRow(uint32_t row, uint16_t color)
{
    if (!g_active)
        return;
    for (uint32_t gy = 0; gy < FONT_GLYPH_H; gy++) {
        uint16_t *dst = Pixel(0, (row * FONT_GLYPH_H) + gy);
        for (uint32_t x = 0; x < g_cols * FONT_GLYPH_W; x++)
            dst[x] = color;
    }
}

void DisplayScrollUp(uint16_t color)
{
    if (!g_active)
        return;
    uint32_t line_bytes = g_gfx.info.mode.stride * FONT_GLYPH_H;
    memmove(g_fb, g_fb + line_bytes, line_bytes * (g_rows - 1U));
    DisplayClearRow(g_rows - 1U, color);
}

void DisplayClear(uint16_t color)
{
    if (!g_active)
        return;
    for (uint32_t y = 0; y < g_gfx.info.mode.height; y++) {
        uint16_t *dst = Pixel(0, y);
        for (uint32_t x = 0; x < g_gfx.info.mode.width; x++)
            dst[x] = color;
    }
}

void DisplaySetActive(bool active) { g_active = active; }

const GfxConn *DisplayConn(void) { return &g_gfx; }

Err DisplayInit(Loop *loop, LoopFn on_bell)
{
    TRY(OpenDisplay(&g_gfx,
                    &(GfxSpec){.timeout = DISPLAY_WAIT_MS, .loop = loop, .on_bell = on_bell}));
    const GfxMode *mode = &g_gfx.info.mode;
    g_fb = g_gfx.fb.ptr;
    g_active = g_gfx.info.active != 0;
    g_cols = mode->width / FONT_GLYPH_W;
    g_rows = mode->height / FONT_GLYPH_H;
    if (g_cols > MAX_COLS)
        g_cols = MAX_COLS;
    if (g_rows > MAX_ROWS)
        g_rows = MAX_ROWS;
    if (mode->format != GFX_FMT_RGB565 || g_cols == 0 || g_rows == 0) {
        CloseDisplay(&g_gfx);
        return ERR_BADARG;
    }
    return ZUZU_OK;
}
