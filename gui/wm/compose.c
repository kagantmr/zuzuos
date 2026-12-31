#include "wm.h"

#include <stdlib.h>
#include <string.h>

#include "blend.h"
#include "logo.h"
#include "ui_font.h"

#define MAX_DIRTY 32
#define CURSOR_W 12
#define CURSOR_H 19

#define WALL_LOGO_OPACITY 28U
#define GLYPH_W 8
#define GLYPH_H 7

static const char *const k_cursor[CURSOR_H] = {
    "X           ", "XX          ", "X.X         ", "X..X        ", "X...X       ",
    "X....X      ", "X.....X     ", "X......X    ", "X.......X   ", "X........X  ",
    "X.........X ", "X......XXXXX", "X...X..X    ", "X..XX..X    ", "X.X  X..X   ",
    "XX   X..X   ", "X     X..X  ", "      X..X  ", "       XX   ",
};

static const char *const k_close_glyph[GLYPH_H] = {
    "XX    XX", " XX  XX ", "  XXXX  ", "   XX   ", "  XXXX  ", " XX  XX ", "XX    XX",
};

Theme g_theme;

static uint16_t *g_shadow;
static uint16_t *g_behind;
static uint16_t *g_fb;
static uint32_t g_stride;
static Rect g_dirty[MAX_DIRTY];
static int g_ndirty;
static int32_t g_cx;
static int32_t g_cy;

bool RectEmpty(Rect r) { return r.w <= 0 || r.h <= 0; }

Rect RectIntersect(Rect a, Rect b)
{
    int32_t x1 = a.x > b.x ? a.x : b.x;
    int32_t y1 = a.y > b.y ? a.y : b.y;
    int32_t x2 = (a.x + a.w) < (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    int32_t y2 = (a.y + a.h) < (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    return (Rect){x1, y1, x2 - x1, y2 - y1};
}

Rect RectUnion(Rect a, Rect b)
{
    if (RectEmpty(a))
        return b;
    if (RectEmpty(b))
        return a;
    int32_t x1 = a.x < b.x ? a.x : b.x;
    int32_t y1 = a.y < b.y ? a.y : b.y;
    int32_t x2 = (a.x + a.w) > (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    int32_t y2 = (a.y + a.h) > (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    return (Rect){x1, y1, x2 - x1, y2 - y1};
}

bool RectContains(Rect r, int32_t x, int32_t y)
{
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

Rect WinOuter(const Window *w)
{
    if (w->layer != WM_LAYER_NORMAL)
        return w->surf;
    return (Rect){w->surf.x - WM_BORDER, w->surf.y - WM_TITLE_H - WM_BORDER,
                  w->surf.w + 2 * WM_BORDER, w->surf.h + WM_TITLE_H + 2 * WM_BORDER};
}

Rect WinTitleBar(const Window *w)
{
    return (Rect){w->surf.x, w->surf.y - WM_TITLE_H, w->surf.w, WM_TITLE_H};
}

#define BUTTON_W 16
#define BUTTON_H 14

Rect WinCloseButton(const Window *w)
{
    Rect t = WinTitleBar(w);
    return (Rect){t.x + t.w - BUTTON_W - 3, t.y + (WM_TITLE_H - BUTTON_H) / 2, BUTTON_W, BUTTON_H};
}

Rect WinMinButton(const Window *w)
{
    Rect c = WinCloseButton(w);
    c.x -= BUTTON_W + 2;
    return c;
}

bool WinVisible(const Window *w) { return w->used && w->drawn && !w->minimized && w->px; }

bool Glass(void) { return g_theme.shape == THEME_SHAPE_GLASS; }

uint16_t Lerp565(uint32_t a, uint32_t b, int32_t num, int32_t den)
{
    uint32_t r = ((a >> 16) & 0xFFU) +
                 (uint32_t)((int32_t)(((b >> 16) & 0xFFU) - ((a >> 16) & 0xFFU)) * num / den);
    uint32_t g = ((a >> 8) & 0xFFU) +
                 (uint32_t)((int32_t)(((b >> 8) & 0xFFU) - ((a >> 8) & 0xFFU)) * num / den);
    uint32_t bl = (a & 0xFFU) + (uint32_t)((int32_t)((b & 0xFFU) - (a & 0xFFU)) * num / den);
    return RGB565(r, g, bl);
}

static uint16_t Mix565(uint16_t dst, uint32_t rgb, uint32_t a)
{
    uint32_t dr = (dst >> 11) & 0x1FU;
    uint32_t dg = (dst >> 5) & 0x3FU;
    uint32_t db = dst & 0x1FU;
    uint32_t sr = (rgb >> 19) & 0x1FU;
    uint32_t sg = (rgb >> 10) & 0x3FU;
    uint32_t sb = (rgb >> 3) & 0x1FU;
    dr = (dr * (255U - a) + sr * a) / 255U;
    dg = (dg * (255U - a) + sg * a) / 255U;
    db = (db * (255U - a) + sb * a) / 255U;
    return (uint16_t)((dr << 11) | (dg << 5) | db);
}

static void BlendInto(uint16_t *buf, Rect clip, int32_t x, int32_t y, const uint8_t *mask,
                      int32_t w, int32_t h, uint32_t rgb, uint32_t opacity)
{
    Rect r = RectIntersect(clip, (Rect){x, y, w, h});
    for (int32_t py = r.y; py < r.y + r.h; py++) {
        const uint8_t *m = mask + ((py - y) * w) + (r.x - x);
        uint16_t *row = buf + (py * g_screen_w) + r.x;
        for (int32_t px = 0; px < r.w; px++) {
            uint32_t a = (uint32_t)m[px] * opacity / 255U;
            if (a)
                row[px] = Mix565(row[px], rgb, a);
        }
    }
}

void Blend(Rect clip, int32_t x, int32_t y, const uint8_t *mask, int32_t w, int32_t h, uint32_t rgb,
           uint32_t opacity)
{
    BlendInto(g_shadow, clip, x, y, mask, w, h, rgb, opacity);
}

uint16_t Rgb565(uint32_t rgb) { return RGB565((rgb >> 16) & 0xFFU, (rgb >> 8) & 0xFFU, rgb & 0xFFU); }

/** @brief Fills with the desktop colour, or its dithered gradient in a glass theme. */
static void PaintBase(Rect clip)
{
    if (!Glass()) {
        Fill(clip, clip, Rgb565(g_theme.desktop));
        return;
    }
    static const uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    uint32_t a = g_theme.desktop;
    uint32_t b = g_theme.desktop_end;
    for (int32_t y = clip.y; y < clip.y + clip.h; y++) {
        uint32_t chan[3];
        for (int i = 0; i < 3; i++) {
            int32_t from = (int32_t)((a >> (16 - (8 * i))) & 0xFFU);
            int32_t to = (int32_t)((b >> (16 - (8 * i))) & 0xFFU);
            chan[i] = (uint32_t)((from * 16) + ((to - from) * 16 * y / g_screen_h));
        }
        uint16_t shade[4];
        for (int i = 0; i < 4; i++) {
            uint32_t d = kBayer[y & 3][i];
            uint32_t red = (chan[0] + (d * 8U)) >> 7;
            uint32_t green = (chan[1] + (d * 4U)) >> 6;
            uint32_t blue = (chan[2] + (d * 8U)) >> 7;
            red = red > 31U ? 31U : red;
            green = green > 63U ? 63U : green;
            blue = blue > 31U ? 31U : blue;
            shade[i] = (uint16_t)((red << 11) | (green << 5) | blue);
        }
        uint16_t *row = g_shadow + (y * g_screen_w);
        for (int32_t x = clip.x; x < clip.x + clip.w; x++)
            row[x] = shade[x & 3];
    }
}

#define TILE 8
#define TILE_SCALE 2
#define TILE_OPACITY 26U

/** @brief 8x8 patterns, one byte per row; WM_WALLPAPER_DOTS first. */
static const uint8_t k_tiles[][TILE] = {
    {0x00, 0x22, 0x00, 0x00, 0x00, 0x88, 0x00, 0x00},
    {0xF1, 0xE0, 0x4E, 0x0E, 0x1F, 0x0E, 0xE4, 0xE0},
    {0xFF, 0x80, 0x80, 0x80, 0xFF, 0x08, 0x08, 0x08},
    {0x10, 0x28, 0x44, 0x82, 0x44, 0x28, 0x10, 0x00},
};

#define FRAME_RADIUS 8
#define BUTTON_RADIUS 4
#define CORNER_SAMPLES 8
#define EDGE_OPACITY 110U

/** @brief How much of each pixel a round corner covers, and how much of that is not its edge. */
typedef struct {
    int32_t radius;
    uint8_t cover[FRAME_RADIUS][FRAME_RADIUS];
    uint8_t inner[FRAME_RADIUS][FRAME_RADIUS];
} Corner;

static Corner g_frame_corner;
static Corner g_button_corner;

static void MakeCorner(Corner *c, int32_t radius)
{
    const int32_t n = CORNER_SAMPLES;
    int32_t outer2 = radius * n * 2 * radius * n * 2;
    int32_t inner2 = (radius - 1) * n * 2 * (radius - 1) * n * 2;
    c->radius = radius;
    for (int32_t y = 0; y < radius; y++) {
        for (int32_t x = 0; x < radius; x++) {
            int32_t in = 0;
            int32_t deep = 0;
            for (int32_t s = 0; s < n * n; s++) {
                int32_t dx = ((radius - x) * n * 2) - ((s % n) * 2) - 1;
                int32_t dy = ((radius - y) * n * 2) - ((s / n) * 2) - 1;
                int32_t d = (dx * dx) + (dy * dy);
                in += d <= outer2;
                deep += d <= inner2;
            }
            c->cover[y][x] = (uint8_t)(in * 255 / (n * n));
            c->inner[y][x] = (uint8_t)(deep * 255 / (n * n));
        }
    }
}

/** @brief Blends columns @p x1 to @p x2 of row @p y of a pane with round corners and a lit edge. */
static void PaneRow(Rect clip, Rect r, const Corner *c, int32_t y, int32_t x1, int32_t x2,
                    uint32_t rgb, uint32_t opacity)
{
    if (y < clip.y || y >= clip.y + clip.h)
        return;
    x1 = x1 > clip.x ? x1 : clip.x;
    x2 = x2 < clip.x + clip.w ? x2 : clip.x + clip.w;
    uint16_t *row = g_shadow + (y * g_screen_w);
    uint16_t color = Rgb565(rgb);
    uint16_t edge = Rgb565(g_theme.light);
    int32_t ly = y - r.y < r.y + r.h - 1 - y ? y - r.y : r.y + r.h - 1 - y;
    uint32_t flat = Alpha32(opacity);
    int32_t inset = ly >= c->radius ? 1 : c->radius;
    int32_t flat_end = r.x + r.w - inset < x2 ? r.x + r.w - inset : x2;
    for (int32_t x = x1; x < x2; x++) {
        if (ly > 0 && x >= r.x + inset && x < flat_end) {
            BlendColor(row + x, color, flat_end - x, flat);
            x = flat_end - 1;
            continue;
        }
        int32_t lx = x - r.x < r.x + r.w - 1 - x ? x - r.x : r.x + r.w - 1 - x;
        uint32_t cover = 255U;
        uint32_t inner = 0;
        if (lx < c->radius && ly < c->radius) {
            cover = c->cover[ly][lx];
            inner = c->inner[ly][lx];
        }
        row[x] = Mix16(row[x], color, Alpha32(opacity * cover / 255U));
        row[x] = Mix16(row[x], edge, Alpha32((cover - inner) * EDGE_OPACITY / 255U));
    }
}

/** @brief Colour of row @p i of a glossy bar @p h rows high: a gradient, lighter in its top half. */
static uint32_t GlossRgb(uint32_t top, uint32_t bottom, int32_t i, int32_t h)
{
    uint32_t out = 0;
    int32_t half = h / 2;
    int32_t shine = i < half ? 70 - (40 * i / half) : 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        int32_t a = (int32_t)((top >> shift) & 0xFFU);
        int32_t b = (int32_t)((bottom >> shift) & 0xFFU);
        int32_t v = a + ((b - a) * i / h);
        v += (255 - v) * shine / 255;
        out |= (uint32_t)v << shift;
    }
    return out;
}

static uint32_t g_wall;
static Shm g_wall_shm;
static Rect g_wall_rect;

static void PaintTiles(Rect clip, const uint8_t tile[TILE])
{
    PaintBase(clip);
    uint32_t ink = g_theme.dark ? 0xFFFFFFU : g_theme.light;
    for (int32_t y = clip.y; y < clip.y + clip.h; y++) {
        uint16_t *row = g_shadow + (y * g_screen_w);
        uint8_t bits = tile[(y / TILE_SCALE) % TILE];
        for (int32_t x = clip.x; x < clip.x + clip.w; x++) {
            if (bits & (0x80U >> ((x / TILE_SCALE) % TILE)))
                row[x] = Mix565(row[x], ink, TILE_OPACITY);
        }
    }
}

static void PaintPicture(Rect clip)
{
    Rect r = RectIntersect(clip, g_wall_rect);
    if (r.w != clip.w || r.h != clip.h)
        PaintBase(clip);
    if (RectEmpty(r))
        return;
    const uint16_t *px = g_wall_shm.ptr;
    for (int32_t y = r.y; y < r.y + r.h; y++)
        memcpy(g_shadow + (y * g_screen_w) + r.x,
               px + ((y - g_wall_rect.y) * g_wall_rect.w) + (r.x - g_wall_rect.x),
               (size_t)r.w * sizeof(uint16_t));
}

void ComposeSetWallpaper(uint32_t kind, const Shm *shm, int32_t w, int32_t h)
{
    FreeSharedMemory(&g_wall_shm);
    g_wall = kind;
    g_wall_shm = *shm;
    g_wall_rect = (Rect){(g_screen_w - w) / 2, (g_screen_h - h) / 2, w, h};
    DamageAll();
}

static void PaintWallpaper(Rect clip)
{
    if (g_wall == WM_WALLPAPER_IMAGE) {
        PaintPicture(clip);
        return;
    }
    if (g_wall >= WM_WALLPAPER_DOTS) {
        PaintTiles(clip, k_tiles[g_wall - WM_WALLPAPER_DOTS]);
        return;
    }
    PaintBase(clip);
    if (g_wall == WM_WALLPAPER_PLAIN)
        return;
    BlendInto(g_shadow, clip, (g_screen_w - LOGO_W) / 2, (g_screen_h - LOGO_H) / 2 - 22, k_logo,
              LOGO_W, LOGO_H, Glass() ? g_theme.light : g_theme.title_end, WALL_LOGO_OPACITY);
}

void ComposeInit(uint16_t *fb, uint32_t stride_px)
{
    g_fb = fb;
    g_stride = stride_px;
    size_t pixels = (size_t)g_screen_w * (size_t)g_screen_h;
    g_shadow = malloc(pixels * sizeof(uint16_t));
    g_behind = malloc(pixels * sizeof(uint16_t));
    g_theme = *GetThemeAt(0);
    MakeCorner(&g_frame_corner, FRAME_RADIUS);
    MakeCorner(&g_button_corner, BUTTON_RADIUS);
    g_cx = g_screen_w / 2;
    g_cy = g_screen_h / 2;
    DamageAll();
}

void ComposeSetTheme(const Theme *theme)
{
    g_theme = *theme;
    DamageAll();
}

void Damage(Rect r)
{
    r = RectIntersect(r, (Rect){0, 0, g_screen_w, g_screen_h});
    if (RectEmpty(r))
        return;
    for (int i = 0; i < g_ndirty; i++) {
        Rect u = RectUnion(g_dirty[i], r);
        if ((int64_t)u.w * u.h <= (int64_t)g_dirty[i].w * g_dirty[i].h + (int64_t)r.w * r.h) {
            g_dirty[i] = u;
            return;
        }
    }
    if (g_ndirty == MAX_DIRTY) {
        for (int i = 1; i < g_ndirty; i++)
            g_dirty[0] = RectUnion(g_dirty[0], g_dirty[i]);
        g_ndirty = 1;
        g_dirty[0] = RectUnion(g_dirty[0], r);
        return;
    }
    g_dirty[g_ndirty++] = r;
}

void DamageAll(void)
{
    g_ndirty = 1;
    g_dirty[0] = (Rect){0, 0, g_screen_w, g_screen_h};
}

bool ComposeDirty(void) { return g_ndirty > 0; }

void Fill(Rect clip, Rect r, uint16_t color)
{
    r = RectIntersect(r, clip);
    for (int32_t y = r.y; y < r.y + r.h; y++) {
        uint16_t *row = g_shadow + (y * g_screen_w) + r.x;
        for (int32_t x = 0; x < r.w; x++)
            row[x] = color;
    }
}

static int32_t GlyphIndex(char c)
{
    uint8_t u = (uint8_t)c;
    return (u < UI_FONT_FIRST || u > UI_FONT_LAST ? '?' : u) - UI_FONT_FIRST;
}

int32_t TextWidth(const char *s)
{
    int32_t w = 0;
    for (; *s; s++) {
        int32_t i = GlyphIndex(*s);
        w += k_ui_font_x[i + 1] - k_ui_font_x[i];
    }
    return w;
}

void Text(Rect clip, int32_t x, int32_t y, const char *s, int32_t max_w, uint32_t rgb,
          uint32_t opacity)
{
    int32_t end = x + max_w;
    for (; *s; s++) {
        int32_t i = GlyphIndex(*s);
        int32_t w = k_ui_font_x[i + 1] - k_ui_font_x[i];
        if (x + w > end)
            return;
        Rect g = RectIntersect(clip, (Rect){x, y, w, UI_FONT_H});
        for (int32_t py = g.y; py < g.y + g.h; py++) {
            const uint8_t *m = k_ui_font + ((py - y) * UI_FONT_W) + k_ui_font_x[i] - x;
            uint16_t *row = g_shadow + (py * g_screen_w);
            for (int32_t px = g.x; px < g.x + g.w; px++) {
                uint32_t a = (uint32_t)m[px] * opacity / 255U;
                if (a)
                    row[px] = Mix565(row[px], rgb, a);
            }
        }
        x += w;
    }
}

static void Glyph(Rect clip, int32_t x, int32_t y, const char *const *rows, int32_t w, int32_t h,
                  uint16_t color)
{
    for (int32_t gy = 0; gy < h; gy++) {
        for (int32_t gx = 0; gx < w; gx++) {
            if (rows[gy][gx] == 'X')
                Fill(clip, (Rect){x + gx, y + gy, 1, 1}, color);
        }
    }
}

void Bevel(Rect clip, Rect r, bool sunken)
{
    uint16_t lit = Rgb565(sunken ? g_theme.edge : g_theme.light);
    uint16_t lit2 = Rgb565(sunken ? g_theme.shadow : g_theme.face);
    uint16_t dim = Rgb565(sunken ? g_theme.face : g_theme.shadow);
    uint16_t dim2 = Rgb565(sunken ? g_theme.light : g_theme.edge);
    Fill(clip, (Rect){r.x, r.y, r.w - 1, 1}, lit2);
    Fill(clip, (Rect){r.x, r.y, 1, r.h - 1}, lit2);
    Fill(clip, (Rect){r.x + 1, r.y + 1, r.w - 3, 1}, lit);
    Fill(clip, (Rect){r.x + 1, r.y + 1, 1, r.h - 3}, lit);
    Fill(clip, (Rect){r.x + 1, r.y + r.h - 2, r.w - 2, 1}, dim);
    Fill(clip, (Rect){r.x + r.w - 2, r.y + 1, 1, r.h - 2}, dim);
    Fill(clip, (Rect){r.x, r.y + r.h - 1, r.w, 1}, dim2);
    Fill(clip, (Rect){r.x + r.w - 1, r.y, 1, r.h}, dim2);
}

static void TitleGradient(Rect clip, Rect bar, uint32_t from, uint32_t to)
{
    Rect r = RectIntersect(clip, bar);
    for (int32_t x = r.x; x < r.x + r.w; x++)
        Fill(r, (Rect){x, r.y, 1, r.h}, Lerp565(from, to, x - bar.x, bar.w));
}

#define TITLE_OPACITY 225U
#define TITLE_OPACITY_OFF 200U
#define GLASS_BUTTON_OPACITY 60U

static void GlassButton(Rect clip, Rect r, uint32_t rgb, uint32_t opacity)
{
    for (int32_t y = r.y; y < r.y + r.h; y++)
        PaneRow(clip, r, &g_button_corner, y, r.x, r.x + r.w, rgb, opacity);
}

static void DrawGlassFrame(Rect clip, const Window *w, bool focused)
{
    Rect outer = WinOuter(w);
    Rect in = w->surf;
    int32_t bar_h = in.y - outer.y;
    uint32_t top = focused ? g_theme.title : g_theme.title_off;
    uint32_t bottom = focused ? g_theme.title_end : g_theme.title_off_end;
    for (int32_t y = outer.y; y < outer.y + outer.h; y++) {
        int32_t right = outer.x + outer.w;
        if (y < in.y) {
            PaneRow(clip, outer, &g_frame_corner, y, outer.x, right,
                    GlossRgb(top, bottom, y - outer.y, bar_h),
                    focused ? TITLE_OPACITY : TITLE_OPACITY_OFF);
        } else if (y < in.y + in.h) {
            PaneRow(clip, outer, &g_frame_corner, y, outer.x, in.x, g_theme.face, g_theme.opacity);
            PaneRow(clip, outer, &g_frame_corner, y, in.x + in.w, right, g_theme.face,
                    g_theme.opacity);
        } else {
            PaneRow(clip, outer, &g_frame_corner, y, outer.x, right, g_theme.face,
                    g_theme.opacity);
        }
    }

    Rect bar = WinTitleBar(w);
    if (RectEmpty(RectIntersect(clip, bar)))
        return;
    Rect close = WinCloseButton(w);
    Rect min = WinMinButton(w);
    uint32_t text = focused ? g_theme.title_text : g_theme.title_text_off;
    Text(clip, bar.x + 6, bar.y + (WM_TITLE_H - UI_FONT_H) / 2 - 1, w->title, min.x - bar.x - 12,
         text, 255U);
    GlassButton(clip, close, focused ? g_theme.bad : 0xFFFFFFU,
                focused ? 200U : GLASS_BUTTON_OPACITY);
    GlassButton(clip, min, 0xFFFFFFU, GLASS_BUTTON_OPACITY);
    uint16_t ink = Rgb565(text);
    Glyph(clip, close.x + (close.w - GLYPH_W) / 2, close.y + (close.h - GLYPH_H) / 2,
          k_close_glyph, GLYPH_W, GLYPH_H, ink);
    Fill(clip, (Rect){min.x + 4, min.y + min.h - 5, 8, 2}, ink);
}

static void DrawFrame(Rect clip, const Window *w, bool focused)
{
    if (Glass()) {
        DrawGlassFrame(clip, w, focused);
        return;
    }
    Rect outer = WinOuter(w);
    uint16_t face = Rgb565(g_theme.face);
    Fill(clip, (Rect){outer.x, outer.y, outer.w, WM_BORDER}, face);
    Fill(clip, (Rect){outer.x, outer.y + outer.h - WM_BORDER, outer.w, WM_BORDER}, face);
    Fill(clip, (Rect){outer.x, outer.y, WM_BORDER, outer.h}, face);
    Fill(clip, (Rect){outer.x + outer.w - WM_BORDER, outer.y, WM_BORDER, outer.h}, face);
    Bevel(clip, outer, false);

    Rect bar = WinTitleBar(w);
    if (RectEmpty(RectIntersect(clip, bar)))
        return;
    TitleGradient(clip, bar, focused ? g_theme.title : g_theme.title_off,
                  focused ? g_theme.title_end : g_theme.title_off_end);
    Rect close = WinCloseButton(w);
    Rect min = WinMinButton(w);
    int32_t ty = bar.y + (WM_TITLE_H - UI_FONT_H) / 2;
    uint32_t text = focused ? g_theme.title_text : g_theme.title_text_off;
    Text(clip, bar.x + 6, ty, w->title, min.x - bar.x - 12, text, 255U);

    uint16_t ink = Rgb565(g_theme.text);
    Fill(clip, close, face);
    Bevel(clip, close, false);
    Glyph(clip, close.x + (close.w - GLYPH_W) / 2 - 1, close.y + (close.h - GLYPH_H) / 2 - 1,
          k_close_glyph, GLYPH_W, GLYPH_H, ink);
    Fill(clip, min, face);
    Bevel(clip, min, false);
    Fill(clip, (Rect){min.x + 4, min.y + min.h - 5, 6, 2}, ink);
}

static void DrawSurface(Rect clip, const Window *w)
{
    Rect r = RectIntersect(clip, w->surf);
    if (RectEmpty(r))
        return;
    for (int32_t y = r.y; y < r.y + r.h; y++) {
        int32_t at = ((y - w->surf.y) * w->surf.w) + (r.x - w->surf.x);
        uint16_t *dst = g_shadow + (y * g_screen_w) + r.x;
        if (w->alpha)
            BlendRow(dst, w->px + at, w->alpha + at, r.w);
        else
            memcpy(dst, w->px + at, (size_t)r.w * sizeof(uint16_t));
    }
}

/** @brief Whether nothing shows through the window's surface. */
static bool Opaque(const Window *w)
{
    return !w->alpha || (w->layer != WM_LAYER_DESKTOP && g_theme.opacity == 255U);
}

static bool Covered(Rect r, int from)
{
    for (int s = from; s < g_nstack; s++) {
        const Window *w = &g_win[g_stack[s]];
        if (!WinVisible(w) || !Opaque(w) || w->fade.show < SHOW_FULL)
            continue;
        Rect o = w->surf;
        if (r.x >= o.x && r.y >= o.y && r.x + r.w <= o.x + o.w && r.y + r.h <= o.y + o.h)
            return true;
    }
    return false;
}

static void DrawWindow(Rect clip, const Window *w, bool focused)
{
    if (w->layer == WM_LAYER_NORMAL)
        DrawFrame(clip, w, focused);
    DrawSurface(clip, w);
}

/** @brief Draws a window part way through its fade, moved down by what is left of its slide. */
static void DrawFading(Rect clip, const Window *w, bool focused)
{
    Window moved = *w;
    moved.surf.y += w->fade.slide * (int32_t)(SHOW_FULL - w->fade.show) / (int32_t)SHOW_FULL;
    Rect r = RectIntersect(clip, WinOuter(&moved));
    if (RectEmpty(r) || w->fade.show == 0)
        return;
    size_t bytes = (size_t)r.w * sizeof(uint16_t);
    for (int32_t y = r.y; y < r.y + r.h; y++) {
        size_t at = ((size_t)y * (size_t)g_screen_w) + (size_t)r.x;
        memcpy(g_behind + at, g_shadow + at, bytes);
    }
    DrawWindow(r, &moved, focused);
    for (int32_t y = r.y; y < r.y + r.h; y++) {
        size_t at = ((size_t)y * (size_t)g_screen_w) + (size_t)r.x;
        BlendRowFlat(g_shadow + at, g_behind + at, r.w, SHOW_FULL - w->fade.show);
    }
}

static void DrawGhosts(Rect clip)
{
    const Ghost *g;
    for (int i = 0; (g = AnimGhost(i)) != NULL; i++) {
        if (g->pixels)
            DrawFading(clip, &g->win, g->focused);
    }
}

static void Paint(Rect clip)
{
    if (g_booting) {
        SplashPaint(clip);
        return;
    }
    int first = 0;
    for (int s = g_nstack - 1; s >= 0; s--) {
        if (Covered(clip, s)) {
            first = s;
            break;
        }
    }
    if (first == 0 && !Covered(clip, 0)) {
        PaintWallpaper(clip);
    }
    bool ghosts = false;
    for (int s = first; s < g_nstack; s++) {
        const Window *w = &g_win[g_stack[s]];
        if (w->layer == WM_LAYER_PANEL && !ghosts) {
            DrawGhosts(clip);
            ghosts = true;
        }
        bool focused = g_stack[s] == g_focus;
        if (w->drawn && w->fade.active)
            DrawFading(clip, w, focused);
        else if (WinVisible(w) && !RectEmpty(RectIntersect(clip, WinOuter(w))))
            DrawWindow(clip, w, focused);
    }
    if (!ghosts)
        DrawGhosts(clip);
}

static uint32_t g_brightness = 255;

static void Present(Rect r)
{
    if (g_brightness >= 255) {
        for (int32_t y = r.y; y < r.y + r.h; y++)
            memcpy(g_fb + (y * (int32_t)g_stride) + r.x, g_shadow + (y * g_screen_w) + r.x,
                   (size_t)r.w * sizeof(uint16_t));
        return;
    }
    uint32_t f = g_brightness;
    for (int32_t y = r.y; y < r.y + r.h; y++) {
        const uint16_t *src = g_shadow + (y * g_screen_w) + r.x;
        uint16_t *dst = g_fb + (y * (int32_t)g_stride) + r.x;
        for (int32_t x = 0; x < r.w; x++) {
            uint32_t c = src[x];
            uint32_t rr = (((c >> 11) & 0x1FU) * f) >> 8;
            uint32_t gg = (((c >> 5) & 0x3FU) * f) >> 8;
            uint32_t bb = ((c & 0x1FU) * f) >> 8;
            dst[x] = (uint16_t)((rr << 11) | (gg << 5) | bb);
        }
    }
}

void ComposeSetBrightness(uint32_t level)
{
    level = level > 255U ? 255U : level;
    if (level == g_brightness)
        return;
    g_brightness = level;
    DamageAll();
}

static Rect CursorRect(int32_t x, int32_t y) { return (Rect){x, y, CURSOR_W, CURSOR_H}; }

static void DrawCursor(void)
{
    Rect r = RectIntersect(CursorRect(g_cx, g_cy), (Rect){0, 0, g_screen_w, g_screen_h});
    for (int32_t y = r.y; y < r.y + r.h; y++) {
        const char *line = k_cursor[y - g_cy];
        uint16_t *row = g_fb + (y * (int32_t)g_stride);
        for (int32_t x = r.x; x < r.x + r.w; x++) {
            char c = line[x - g_cx];
            if (c == 'X')
                row[x] = 0x0000;
            else if (c == '.')
                row[x] = 0xFFFF;
        }
    }
}

void ComposeFlush(bool to_screen)
{
    int n = g_ndirty;
    g_ndirty = 0;
    for (int i = 0; i < n; i++)
        Paint(g_dirty[i]);
    if (!to_screen)
        return;
    bool cursor = false;
    for (int i = 0; i < n; i++) {
        Present(g_dirty[i]);
        if (!RectEmpty(RectIntersect(g_dirty[i], CursorRect(g_cx, g_cy))))
            cursor = true;
    }
    if (cursor && !g_booting)
        DrawCursor();
}

void CursorMove(int32_t x, int32_t y, bool to_screen)
{
    if (x == g_cx && y == g_cy)
        return;
    Rect old = RectIntersect(CursorRect(g_cx, g_cy), (Rect){0, 0, g_screen_w, g_screen_h});
    g_cx = x;
    g_cy = y;
    if (!to_screen || g_booting)
        return;
    if (!RectEmpty(old))
        Present(old);
    DrawCursor();
}
