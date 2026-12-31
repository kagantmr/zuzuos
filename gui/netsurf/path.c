/**
 * @file
 * @brief Draws filled and stroked paths, for SVG images, with FreeType's rasteriser.
 *
 * NetSurf's framebuffer frontend has no path plotter. FreeType turns outlines into coverage masks
 * for glyphs already; this gives it the path instead, and draws the mask as a glyph.
 */

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_STROKER_H

#include <libnsfb.h>
#include <libnsfb_plot.h>

/* netsurf/plotters.h needs it first. */
#include "utils/errors.h"

#include "netsurf/plot_style.h"
#include "netsurf/plotters.h"

#include "zuzu_netsurf.h"

/** @brief Furthest a point may be from the origin, in pixels, for FreeType's fixed-point sums. */
#define COORD_MAX 8000.0F

/** @brief Most points and contours an FT_Outline can hold. */
#define OUTLINE_MAX 32767U

static FT_Library g_ft;

/** @brief Walks a path, giving each point in FreeType's coordinates: 26.6, y upwards. */
typedef struct {
    const float *p;
    unsigned int n;
    unsigned int i;
    const float *m;
} Walk;

static FT_Pos Fixed(float v) { return (FT_Pos)lrintf(fmaxf(-COORD_MAX, fminf(COORD_MAX, v)) * 64); }

static FT_Vector Point(Walk *w)
{
    float x = w->p[w->i];
    float y = w->p[w->i + 1];
    w->i += 2;
    return (FT_Vector){Fixed((w->m[0] * x) + (w->m[2] * y) + w->m[4]),
                       -Fixed((w->m[1] * x) + (w->m[3] * y) + w->m[5])};
}

/** @brief Reads the next command; false at the end of the path or if it is malformed. */
static bool Next(Walk *w, int *cmd)
{
    if (w->i >= w->n)
        return false;
    *cmd = (int)w->p[w->i++];
    unsigned int args = 0;
    if (*cmd == PLOTTER_PATH_MOVE || *cmd == PLOTTER_PATH_LINE)
        args = 2;
    else if (*cmd == PLOTTER_PATH_BEZIER)
        args = 6;
    else if (*cmd != PLOTTER_PATH_CLOSE)
        return false;
    return w->n - w->i >= args;
}

/** @brief Draws an outline, which may be moved, in one colour. */
static void Draw(nsfb_t *nsfb, FT_Outline *outline, colour c)
{
    FT_BBox box;
    nsfb_bbox_t clip;
    FT_Outline_Get_CBox(outline, &box);
    nsfb_plot_get_clip(nsfb, &clip);

    nsfb_bbox_t loc = {.x0 = (int)(box.xMin >> 6),
                       .y0 = (int)-((box.yMax + 63) >> 6),
                       .x1 = (int)((box.xMax + 63) >> 6),
                       .y1 = (int)-(box.yMin >> 6)};
    if (loc.x0 < clip.x0)
        loc.x0 = clip.x0;
    if (loc.y0 < clip.y0)
        loc.y0 = clip.y0;
    if (loc.x1 > clip.x1)
        loc.x1 = clip.x1;
    if (loc.y1 > clip.y1)
        loc.y1 = clip.y1;
    if (loc.x0 >= loc.x1 || loc.y0 >= loc.y1)
        return;

    int width = loc.x1 - loc.x0;
    int height = loc.y1 - loc.y0;
    FT_Bitmap mask = {.rows = (unsigned int)height,
                      .width = (unsigned int)width,
                      .pitch = width,
                      .buffer = calloc((size_t)height, (size_t)width),
                      .num_grays = 256,
                      .pixel_mode = FT_PIXEL_MODE_GRAY};
    if (!mask.buffer)
        return;
    FT_Outline_Translate(outline, -(FT_Pos)loc.x0 * 64, (FT_Pos)loc.y1 * 64);
    if (FT_Outline_Get_Bitmap(g_ft, outline, &mask) == 0)
        nsfb_plot_glyph8(nsfb, &loc, mask.buffer, mask.pitch, c);
    free(mask.buffer);
}

static void Add(FT_Outline *o, FT_Vector v, unsigned char tag)
{
    o->points[o->n_points] = v;
    o->tags[o->n_points++] = tag;
}

/** @brief Ends the contour begun at point @p first, if it has any points. */
static void EndContour(FT_Outline *o, int first)
{
    if (o->n_points > first)
        o->contours[o->n_contours++] = o->n_points - 1;
}

static void Fill(nsfb_t *nsfb, Walk w, colour c)
{
    unsigned int points = 0;
    unsigned int contours = 1;
    int cmd;
    for (Walk count = w; Next(&count, &cmd);) {
        unsigned int args = cmd == PLOTTER_PATH_BEZIER ? 6 : cmd == PLOTTER_PATH_CLOSE ? 0 : 2;
        count.i += args;
        /* A line or curve straight after a close adds that contour's start again. */
        points += (args / 2) + (cmd == PLOTTER_PATH_CLOSE);
        contours += cmd == PLOTTER_PATH_MOVE || cmd == PLOTTER_PATH_CLOSE;
    }
    FT_Outline o;
    if (points == 0 || points > OUTLINE_MAX || contours > OUTLINE_MAX ||
        FT_Outline_New(g_ft, points, (FT_Int)contours, &o) != 0)
        return;
    o.n_points = 0;
    o.n_contours = 0;

    int first = 0;
    FT_Vector start = {0};
    bool closed = false;
    while (Next(&w, &cmd)) {
        if (cmd == PLOTTER_PATH_MOVE || cmd == PLOTTER_PATH_CLOSE) {
            EndContour(&o, first);
            first = o.n_points;
            closed = cmd == PLOTTER_PATH_CLOSE;
            if (!closed) {
                start = Point(&w);
                Add(&o, start, FT_CURVE_TAG_ON);
            }
            continue;
        }
        if (closed)
            Add(&o, start, FT_CURVE_TAG_ON);
        closed = false;
        if (cmd == PLOTTER_PATH_BEZIER) {
            Add(&o, Point(&w), FT_CURVE_TAG_CUBIC);
            Add(&o, Point(&w), FT_CURVE_TAG_CUBIC);
        }
        Add(&o, Point(&w), FT_CURVE_TAG_ON);
    }
    EndContour(&o, first);
    Draw(nsfb, &o, c);

    /* FreeType frees what the counts it allocated say. */
    o.n_points = (__typeof__(o.n_points))points;
    o.n_contours = (__typeof__(o.n_contours))contours;
    FT_Outline_Done(g_ft, &o);
}

/** @brief Tells whether the subpath that continues at @p w ends without being closed. */
static bool Open(Walk w)
{
    int cmd;
    while (Next(&w, &cmd) && cmd != PLOTTER_PATH_MOVE) {
        if (cmd == PLOTTER_PATH_CLOSE)
            return false;
        w.i += cmd == PLOTTER_PATH_BEZIER ? 6 : 2;
    }
    return true;
}

/** @brief Tells whether two points are less than two 64ths of a pixel apart. */
static bool Near(FT_Vector a, FT_Vector b) { return labs(a.x - b.x) < 2 && labs(a.y - b.y) < 2; }

static void Stroke(nsfb_t *nsfb, Walk w, float width, colour c)
{
    FT_Stroker stroker;
    if (FT_Stroker_New(g_ft, &stroker) != 0)
        return;
    FT_Stroker_Set(stroker, Fixed(fmaxf(width, 1.0F) / 2), FT_STROKER_LINECAP_BUTT,
                   FT_STROKER_LINEJOIN_MITER_FIXED, 4 * 0x10000);

    int cmd;
    bool drawing = false;
    FT_Vector start = {0};
    FT_Vector at = {0};
    while (Next(&w, &cmd)) {
        if (cmd == PLOTTER_PATH_MOVE || cmd == PLOTTER_PATH_CLOSE) {
            if (drawing)
                FT_Stroker_EndSubPath(stroker);
            drawing = false;
            if (cmd == PLOTTER_PATH_MOVE)
                start = Point(&w);
            at = start;
            continue;
        }
        Walk rest = w;
        rest.i--;
        FT_Vector a = Point(&w);
        FT_Vector b = a;
        FT_Vector end = a;
        if (cmd == PLOTTER_PATH_BEZIER) {
            b = Point(&w);
            end = Point(&w);
        }
        /* FreeType reads out of bounds if all of a subpath's segments are this short. */
        if (Near(at, a) && Near(a, b) && Near(b, end))
            continue;
        if (!drawing)
            FT_Stroker_BeginSubPath(stroker, &at, Open(rest));
        drawing = true;
        if (cmd == PLOTTER_PATH_LINE)
            FT_Stroker_LineTo(stroker, &end);
        else
            FT_Stroker_CubicTo(stroker, &a, &b, &end);
        at = end;
    }
    if (drawing)
        FT_Stroker_EndSubPath(stroker);

    FT_UInt points = 0;
    FT_UInt contours = 0;
    FT_Outline o;
    if (FT_Stroker_GetCounts(stroker, &points, &contours) == 0 && points > 0 &&
        points <= OUTLINE_MAX && contours <= OUTLINE_MAX &&
        FT_Outline_New(g_ft, points, (FT_Int)contours, &o) == 0) {
        o.n_points = 0;
        o.n_contours = 0;
        FT_Stroker_Export(stroker, &o);
        Draw(nsfb, &o, c);
        FT_Outline_Done(g_ft, &o);
    }
    FT_Stroker_Done(stroker);
}

void PathPlot(nsfb_t *nsfb, const plot_style_t *style, const float *p, unsigned int n,
              const float transform[6])
{
    if (!g_ft && FT_Init_FreeType(&g_ft) != 0)
        return;
    Walk w = {.p = p, .n = n, .m = transform};
    if (style->fill_colour != NS_TRANSPARENT)
        Fill(nsfb, w, style->fill_colour);
    if (style->stroke_colour != NS_TRANSPARENT && style->stroke_width > 0) {
        float scale = sqrtf(fabsf((transform[0] * transform[3]) - (transform[1] * transform[2])));
        Stroke(nsfb, w, plot_style_fixed_to_float(style->stroke_width) * scale,
               style->stroke_colour);
    }
}
