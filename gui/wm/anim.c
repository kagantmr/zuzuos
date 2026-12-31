/**
 * @file
 * @brief Fades windows in and out as they open, close, minimize and come back.
 */

#include "wm.h"

#include <stdlib.h>
#include <string.h>
#include <zuzu/uptime.h>

#define ANIM_MS 180U
#define MAX_GHOSTS 4
#define OPEN_SLIDE 14
#define MINIMIZE_SLIDE 44

static Ghost g_ghosts[MAX_GHOSTS];

/** @brief The window's frame wherever it can be while it moves. */
Rect AnimReach(const Window *w)
{
    Rect r = WinOuter(w);
    if (w->fade.active)
        r.h += w->fade.slide;
    return r;
}

static void Begin(Window *w, uint8_t to, int32_t slide)
{
    Fade *f = &w->fade;
    if (slide < f->slide && f->show > 0 && f->show < SHOW_FULL)
        slide = f->slide;
    f->from = f->show;
    f->to = to;
    f->slide = slide;
    f->start = GetUptimeMs();
    f->active = true;
    Damage(AnimReach(w));
}

void AnimShow(Window *w, bool restored)
{
    if (w->layer != WM_LAYER_NORMAL || g_booting) {
        w->fade.show = SHOW_FULL;
        return;
    }
    Begin(w, SHOW_FULL, restored ? MINIMIZE_SLIDE : OPEN_SLIDE);
}

void AnimHide(Window *w)
{
    if (g_booting)
        w->fade.show = 0;
    else
        Begin(w, 0, MINIMIZE_SLIDE);
}

static void FreeGhost(Ghost *g)
{
    free(g->pixels);
    *g = (Ghost){0};
}

void AnimClose(const Window *w, bool focused)
{
    if (w->layer != WM_LAYER_NORMAL || g_booting || !WinVisible(w))
        return;
    Ghost *g = NULL;
    for (int i = 0; i < MAX_GHOSTS && !g; i++) {
        if (!g_ghosts[i].pixels)
            g = &g_ghosts[i];
    }
    if (!g)
        return;
    size_t n = (size_t)w->surf.w * (size_t)w->surf.h;
    size_t size = n * (w->alpha ? 3U : 2U);
    g->pixels = malloc(size);
    if (!g->pixels)
        return;
    memcpy(g->pixels, w->px, size);
    g->win = *w;
    g->win.session = NULL;
    g->win.shm = NULL;
    g->win.px = g->pixels;
    g->win.alpha = w->alpha ? (const uint8_t *)(g->pixels + n) : NULL;
    g->focused = focused;
    Begin(&g->win, 0, OPEN_SLIDE);
}

const Ghost *AnimGhost(int i) { return i < MAX_GHOSTS ? &g_ghosts[i] : NULL; }

static bool Step(Window *w, uint64_t now)
{
    Fade *f = &w->fade;
    if (!f->active)
        return false;
    Damage(AnimReach(w));
    uint64_t t = now - f->start;
    if (t >= ANIM_MS) {
        f->show = f->to;
        f->active = false;
    } else {
        int32_t left = (int32_t)((ANIM_MS - t) * 256U / ANIM_MS);
        int32_t rest = (left * left * left) >> 16;
        f->show = (uint8_t)(f->to + (((int32_t)f->from - f->to) * rest / 256));
    }
    return true;
}

void AnimTick(void)
{
    uint64_t now = GetUptimeMs();
    for (int i = 0; i < (int)WM_MAX_WINDOWS; i++) {
        if (g_win[i].used)
            (void)Step(&g_win[i], now);
    }
    for (int i = 0; i < MAX_GHOSTS; i++) {
        Ghost *g = &g_ghosts[i];
        if (g->pixels && Step(&g->win, now) && !g->win.fade.active)
            FreeGhost(g);
    }
}

bool AnimRunning(void)
{
    for (int i = 0; i < (int)WM_MAX_WINDOWS; i++) {
        if (g_win[i].used && g_win[i].fade.active)
            return true;
    }
    for (int i = 0; i < MAX_GHOSTS; i++) {
        if (g_ghosts[i].pixels)
            return true;
    }
    return false;
}
