/**
 * @file
 * @brief wm's service: windows and what clients can do with them.
 */

#include "wm.h"

#include <msg/server.h>
#include <string.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "wm"
#include <util/log.h>

#define CASCADE_STEP 32
#define CASCADE_SLOTS 6

Window g_win[WM_MAX_WINDOWS];
int g_stack[WM_MAX_WINDOWS];
int g_nstack;
int g_focus = -1;

static uint32_t g_next_id = 1;
static uint32_t g_cascade;

void WinSignal(int i, uint32_t events)
{
    Window *w = &g_win[i];
    if (!w->used)
        return;
    __atomic_fetch_or(&w->shm->events, events, __ATOMIC_RELEASE);
    (void)NotifySession(w->session);
}

void WinNotifyEvery(uint32_t events)
{
    for (int i = 0; i < (int)WM_MAX_WINDOWS; i++) {
        if (g_win[i].used)
            WinSignal(i, events);
    }
}

static void SetTheme(const Theme *theme)
{
    ComposeSetTheme(theme);
    for (int i = 0; i < (int)WM_MAX_WINDOWS; i++) {
        Window *w = &g_win[i];
        if (!w->used || w->layer != WM_LAYER_NORMAL)
            continue;
        if (w->surf.y < WM_TITLE_H + WM_BORDER)
            w->surf.y = WM_TITLE_H + WM_BORDER;
        if (w->surf.x < WM_BORDER)
            w->surf.x = WM_BORDER;
    }
    WinNotifyEvery(WM_EVT_THEME);
    LOG_INFO(LOG_TAG, "theme %s", theme->name);
}

void WinNotifyAll(uint32_t events)
{
    for (int i = 0; i < (int)WM_MAX_WINDOWS; i++) {
        if (g_win[i].used && g_win[i].layer != WM_LAYER_NORMAL)
            WinSignal(i, events);
    }
}

static int StackIndex(int i)
{
    for (int s = 0; s < g_nstack; s++) {
        if (g_stack[s] == i)
            return s;
    }
    return -1;
}

static void StackRemove(int i)
{
    int s = StackIndex(i);
    if (s < 0)
        return;
    memmove(&g_stack[s], &g_stack[s + 1], (size_t)(g_nstack - s - 1) * sizeof(int));
    g_nstack--;
}

void WinRaise(int i)
{
    StackRemove(i);
    int s = g_nstack;
    while (s > 0 && g_win[g_stack[s - 1]].layer > g_win[i].layer)
        s--;
    memmove(&g_stack[s + 1], &g_stack[s], (size_t)(g_nstack - s) * sizeof(int));
    g_stack[s] = i;
    g_nstack++;
    Damage(WinOuter(&g_win[i]));
}

void WinFocus(int i)
{
    Window *w = &g_win[i];
    if (w->layer != WM_LAYER_NORMAL)
        return;
    if (w->minimized) {
        w->minimized = false;
        AnimShow(w, true);
    }
    WinRaise(i);
    if (g_focus != i) {
        if (g_focus >= 0 && g_win[g_focus].used)
            Damage(WinOuter(&g_win[g_focus]));
        g_focus = i;
    }
    WinNotifyAll(WM_EVT_WINDOWS);
}

void WinFocusTopmost(void)
{
    int old = g_focus;
    g_focus = -1;
    for (int s = g_nstack - 1; s >= 0; s--) {
        Window *w = &g_win[g_stack[s]];
        if (w->layer == WM_LAYER_NORMAL && !w->minimized) {
            g_focus = g_stack[s];
            Damage(WinOuter(w));
            break;
        }
    }
    if (old != g_focus)
        WinNotifyAll(WM_EVT_WINDOWS);
}

void WinMinimize(int i)
{
    Window *w = &g_win[i];
    if (w->layer != WM_LAYER_NORMAL || w->minimized)
        return;
    w->minimized = true;
    AnimHide(w);
    Damage(WinOuter(w));
    if (g_focus == i)
        WinFocusTopmost();
    WinNotifyAll(WM_EVT_WINDOWS);
}

void WinDestroy(int i)
{
    Window *w = &g_win[i];
    if (!w->used)
        return;
    Damage(WinOuter(w));
    AnimClose(w, g_focus == i);
    InputWindowGone(i);
    StackRemove(i);
    *w = (Window){0};
    if (g_focus == i)
        WinFocusTopmost();
    WinNotifyAll(WM_EVT_WINDOWS);
}

int WinAt(int32_t x, int32_t y)
{
    for (int s = g_nstack - 1; s >= 0; s--) {
        const Window *w = &g_win[g_stack[s]];
        if (WinVisible(w) && RectContains(WinOuter(w), x, y))
            return g_stack[s];
    }
    return -1;
}

static int FindWindow(uint32_t id)
{
    for (int i = 0; i < (int)WM_MAX_WINDOWS; i++) {
        if (g_win[i].used && g_win[i].id == id)
            return i;
    }
    return -1;
}

static void Place(Window *w, const WmStartRequest *req)
{
    if (w->layer != WM_LAYER_NORMAL) {
        w->surf.x = req->x;
        w->surf.y = req->y;
        return;
    }
    int32_t left = 60;
    int32_t bottom = g_screen_h;
    for (int i = 0; i < (int)WM_MAX_WINDOWS; i++) {
        const Window *d = &g_win[i];
        if (d->used && d->layer == WM_LAYER_DESKTOP && d->surf.x + d->surf.w + 16 > left)
            left = d->surf.x + d->surf.w + 16;
        if (d->used && d->layer == WM_LAYER_PANEL && d->surf.y > 0 && d->surf.y < bottom)
            bottom = d->surf.y;
    }
    int32_t step = (int32_t)(g_cascade++ % CASCADE_SLOTS) * CASCADE_STEP;
    int32_t x = left + step;
    int32_t y = WM_TITLE_H + 24 + step;
    if (x + w->surf.w > g_screen_w)
        x = g_screen_w - w->surf.w - WM_BORDER;
    if (y + w->surf.h + WM_BORDER > bottom)
        y = bottom - w->surf.h - WM_BORDER;
    w->surf.x = x < WM_BORDER ? WM_BORDER : x;
    w->surf.y = y < WM_TITLE_H + WM_BORDER ? WM_TITLE_H + WM_BORDER : y;
}

/* ---- windows ---- */

/** @brief The window of the caller's session. */
static int *Index(const Request *r) { return r->session->state; }

static Err OnStart(Request *r, const void *msg)
{
    const WmStartRequest *req = msg;
    const Shm *shm = &r->session->shm;
    if (req->width == 0 || req->height == 0 || req->width > (uint32_t)g_screen_w ||
        req->height > (uint32_t)g_screen_h || req->layer > WM_LAYER_PANEL ||
        shm->size - WM_PIXELS_OFFSET <
            (size_t)req->width * req->height * ((req->flags & WM_WINDOW_ALPHA) ? 3U : 2U))
        return ERR_BADARG;
    int i = 0;
    while (i < (int)WM_MAX_WINDOWS && g_win[i].used)
        i++;
    if (i == (int)WM_MAX_WINDOWS)
        return ERR_BUSY;

    *Index(r) = i;
    Window *w = &g_win[i];
    *w = (Window){.used = true,
                  .id = g_next_id++,
                  .layer = req->layer,
                  .surf = {0, 0, (int32_t)req->width, (int32_t)req->height},
                  .session = r->session,
                  .shm = shm->ptr,
                  .px = (const uint16_t *)((const uint8_t *)shm->ptr + WM_PIXELS_OFFSET)};
    if (req->flags & WM_WINDOW_ALPHA)
        w->alpha = (const uint8_t *)(w->px + ((size_t)req->width * req->height));
    w->shm->events = WM_EVT_FRAME;
    InitInputWriter(&w->input, &w->shm->input);
    memcpy(w->title, req->title, WM_TEXT_MAX - 1);
    Place(w, req);
    WinRaise(i);
    if (w->layer == WM_LAYER_NORMAL)
        WinFocus(i);
    WinNotifyAll(WM_EVT_WINDOWS);
    WinSignal(i, WM_EVT_WINDOWS);
    WmStartReply rep = {.id = w->id};
    (void)ReplyMessage(r, &rep, sizeof(rep));
    return ZUZU_OK;
}

static void OnGone(Session *s) { WinDestroy(*(const int *)s->state); }

static Err OnDamage(Request *r, const void *msg)
{
    const WmDamageRequest *d = msg;
    int i = *Index(r);
    Window *w = &g_win[i];
    if (d->x < 0 || d->y < 0 || d->width > (uint32_t)w->surf.w || d->height > (uint32_t)w->surf.h ||
        d->x > w->surf.w || d->y > w->surf.h)
        return ERR_BADARG;
    Rect rect = RectIntersect((Rect){d->x, d->y, (int32_t)d->width, (int32_t)d->height},
                              (Rect){0, 0, w->surf.w, w->surf.h});
    if (!w->drawn) {
        w->drawn = true;
        AnimShow(w, false);
        Damage(WinOuter(w));
    }
    if (RectEmpty(rect) || !WinVisible(w)) {
        WinSignal(i, WM_EVT_FRAME);
        return ZUZU_OK;
    }
    rect.x += w->surf.x;
    rect.y += w->surf.y;
    Damage(rect);
    w->frame_due = true;
    return ZUZU_OK;
}

static Err OnSetTitle(Request *r, const void *msg)
{
    const WmTextRequest *req = msg;
    Window *w = &g_win[*Index(r)];
    memcpy(w->title, req->text, WM_TEXT_MAX - 1);
    if (w->layer == WM_LAYER_NORMAL)
        Damage(WinTitleBar(w));
    WinNotifyAll(WM_EVT_WINDOWS);
    return ZUZU_OK;
}

/* ---- everything else ---- */

/** @brief Copies a request's text and ends it with a NUL. */
static void CopyText(char out[WM_TEXT_MAX], const WmTextRequest *req)
{
    memcpy(out, req->text, WM_TEXT_MAX);
    out[WM_TEXT_MAX - 1] = '\0';
}

static Err OnInfo(Request *r, const void *msg)
{
    (void)msg;
    WmInfoReply rep = {.width = (uint32_t)g_screen_w, .height = (uint32_t)g_screen_h};
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnList(Request *r, const void *msg)
{
    (void)msg;
    WmList list = {0};
    for (int s = 0; s < g_nstack; s++) {
        const Window *w = &g_win[g_stack[s]];
        WmWindowInfo *e = &list.win[list.count++];
        e->id = w->id;
        e->focused = g_stack[s] == g_focus;
        e->minimized = w->minimized;
        e->layer = (uint8_t)w->layer;
        strncpy(e->title, w->title, WM_LIST_TITLE_MAX - 1);
    }
    return ReplyMessage(r, &list, sizeof(list));
}

static Err OnFocus(Request *r, const void *msg)
{
    const WmIdRequest *req = msg;
    int i = FindWindow(req->id);
    if (i < 0)
        return ERR_NOENT;
    if (r->op == WM_FOCUS)
        WinFocus(i);
    else
        WinMinimize(i);
    return ZUZU_OK;
}

static Err OnGetTheme(Request *r, const void *msg)
{
    (void)msg;
    WmThemeReply rep = {.theme = g_theme};
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnSetTheme(Request *r, const void *msg)
{
    (void)r;
    char name[WM_TEXT_MAX];
    CopyText(name, msg);
    const Theme *theme = FindTheme(name);
    if (!theme)
        return ERR_NOENT;
    SetTheme(theme);
    return ZUZU_OK;
}

static Err OnBootStatus(Request *r, const void *msg)
{
    (void)r;
    char text[WM_TEXT_MAX];
    CopyText(text, msg);
    SplashStatus(text);
    return ZUZU_OK;
}

static Err OnBootDone(Request *r, const void *msg)
{
    (void)r;
    (void)msg;
    SplashFinish();
    return ZUZU_OK;
}

/** @brief The clipboard's text; empty until something is copied. */
static Shm g_clip;
static uint32_t g_clip_len;

static Err OnSetClipboard(Request *r, const void *msg)
{
    const WmClipboardRequest *req = msg;
    uint32_t len = req->len;
    if (len == 0 || len > WM_CLIPBOARD_MAX)
        return ERR_BADARG;
    Handle mem;
    TRY(TakeRequestHandle(r, &mem));
    Shm in;
    Err rc = MapSharedMemory(&in, mem, PROT_READ);
    if (rc != ZUZU_OK) {
        SysCloseHandle(mem);
        return rc;
    }
    /* A new object each time: programs may still be reading the old one. */
    Shm copy = {0};
    rc = len <= in.size ? CreateSharedMemory(&copy, len) : ERR_BADARG;
    if (rc == ZUZU_OK) {
        memcpy(copy.ptr, in.ptr, len);
        FreeSharedMemory(&g_clip);
        g_clip = copy;
        g_clip_len = len;
    }
    FreeSharedMemory(&in);
    return rc;
}

static Err OnGetClipboard(Request *r, const void *msg)
{
    (void)msg;
    if (g_clip_len == 0)
        return ERR_NOENT;
    WmClipboardReply rep = {.len = g_clip_len};
    return ReplyWithHandle(r, &rep, sizeof(rep), g_clip.mem, PERM_MAP);
}

static Err OnSetWallpaper(Request *r, const void *msg)
{
    const WmWallpaperRequest *req = msg;
    if (req->kind > WM_WALLPAPER_IMAGE)
        return ERR_BADARG;
    Shm shm = {0};
    if (req->kind == WM_WALLPAPER_IMAGE) {
        if (req->width == 0 || req->height == 0 || req->width > (uint32_t)g_screen_w ||
            req->height > (uint32_t)g_screen_h)
            return ERR_BADARG;
        Handle mem;
        TRY(TakeRequestHandle(r, &mem));
        Err rc = MapSharedMemory(&shm, mem, PROT_READ);
        if (rc != ZUZU_OK) {
            SysCloseHandle(mem);
            return rc;
        }
        if (shm.size < (size_t)req->width * req->height * sizeof(uint16_t)) {
            FreeSharedMemory(&shm);
            return ERR_BADARG;
        }
    }
    ComposeSetWallpaper(req->kind, &shm, (int32_t)req->width, (int32_t)req->height);
    return ZUZU_OK;
}

static const Op kOps[] = {
    {WM_INFO, sizeof(ProtoRequest), 0, OnInfo},
    {WM_LIST, sizeof(ProtoRequest), 0, OnList},
    {WM_FOCUS, sizeof(WmIdRequest), 0, OnFocus},
    {WM_MINIMIZE, sizeof(WmIdRequest), 0, OnFocus},
    {WM_GET_THEME, sizeof(ProtoRequest), 0, OnGetTheme},
    {WM_SET_THEME, sizeof(WmTextRequest), 0, OnSetTheme},
    {WM_BOOT_STATUS, sizeof(WmTextRequest), 0, OnBootStatus},
    {WM_BOOT_DONE, sizeof(ProtoRequest), 0, OnBootDone},
    {WM_SET_CLIPBOARD, sizeof(WmClipboardRequest), OP_HANDLE, OnSetClipboard},
    {WM_GET_CLIPBOARD, sizeof(ProtoRequest), 0, OnGetClipboard},
    {WM_SET_WALLPAPER, sizeof(WmWallpaperRequest), 0, OnSetWallpaper},
    {WM_DAMAGE, sizeof(WmDamageRequest), OP_SESSION, OnDamage},
    {WM_SET_TITLE, sizeof(WmTextRequest), OP_SESSION, OnSetTitle},
};

Err WmServe(Loop *loop)
{
    static Server server;
    static SessionClass windows = {
        .state_size = sizeof(int),
        .max = WM_MAX_WINDOWS,
        .shm_min = WM_PIXELS_OFFSET,
        .start_min_len = sizeof(WmStartRequest),
        .on_start = OnStart,
        .on_close = OnGone,
    };
    size_t pixels = (size_t)g_screen_w * (size_t)g_screen_h * 3U;
    windows.shm_max = (WM_PIXELS_OFFSET + pixels + 4095U) & ~(size_t)4095U;
    return StartServer(
        &server, loop,
        &(ServerSpec){
            .name = WM_SERVICE, .ops = kOps, .op_count = OP_COUNT(kOps), .sessions = &windows});
}
