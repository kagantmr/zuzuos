/**
 * @file
 * @brief The display service: shares one display between virtual terminals.
 */

#include "gfxsvc.h"
#include <string.h>
#include <zuzu/handle.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "gfxsvc"
#include <util/log.h>

/** @brief Most images a framebuffer may have. */
#define MAX_IMAGES 4U
/** @brief Largest display accepted, in pixels each way. */
#define MAX_PIXELS 16384U
/** @brief No image. */
#define NO_IMAGE UINT32_MAX

/** @brief The display and its driver. */
typedef struct {
    Session *session;     /**< The driver's session, or NULL while there is no display. */
    GfxDrvShm *shm;       /**< Its page. */
    GfxMode mode;         /**< Geometry. */
    Handle fb;            /**< The framebuffer. */
    uint32_t flip_sent;   /**< Flips asked for. */
    uint32_t vsync_seen;  /**< Last frame count seen. */
    bool flip_pending;    /**< The driver has not finished the last flip. */
    bool flip_quiet;      /**< No client asked for that flip. */
    uint32_t flip_target; /**< Its image. */
    uint32_t shown;       /**< Image on screen. */
    uint32_t want;        /**< Image to show after the pending flip, or NO_IMAGE. */
} Display;

Client *g_vts[GFX_MAX_VTS];
int g_active = NO_VT;
int g_switch_to = NO_VT;

static Display g_disp = {.fb = HANDLE_NONE};
static Loop g_loop;
static LoopTimer g_switch_timer;

const GfxMode *DisplayMode(void) { return g_disp.session ? &g_disp.mode : NULL; }

/* ---- driver ---- */

static void SetVsync(bool on)
{
    if (!g_disp.session)
        return;
    g_disp.shm->vsync_on = on ? 1U : 0U;
    (void)NotifySession(g_disp.session);
}

static void DoFlip(uint32_t index, bool quiet)
{
    g_disp.shm->flip_index = index;
    __atomic_store_n(&g_disp.shm->flip_seq, ++g_disp.flip_sent, __ATOMIC_RELEASE);
    g_disp.flip_pending = true;
    g_disp.flip_quiet = quiet;
    g_disp.flip_target = index;
    (void)NotifySession(g_disp.session);
}

/** @brief Puts an image on screen without telling anyone. */
static void ShowImage(uint32_t index)
{
    if (!g_disp.session)
        return;
    if (g_disp.flip_pending) {
        g_disp.flip_quiet = true;
        g_disp.want = index;
        return;
    }
    g_disp.want = NO_IMAGE;
    if (index != g_disp.shown)
        DoFlip(index, true);
}

/* ---- virtual terminals ---- */

void ClientSignal(int vt, uint32_t events)
{
    if (vt == NO_VT || !g_vts[vt])
        return;
    __atomic_fetch_or(&g_vts[vt]->shm->events, events, __ATOMIC_RELEASE);
    (void)NotifySession(g_vts[vt]->session);
}

static void Activate(int vt)
{
    g_active = vt;
    ShowImage(g_vts[vt]->image);
    InputShowPointer();
    ClientSignal(vt, GFX_EVT_ACTIVATE);
    LOG_INFO(LOG_TAG, "vt%d active", vt + 1);
}

static void ActivateNext(int from)
{
    g_active = NO_VT;
    for (uint32_t k = 1; k <= GFX_MAX_VTS; k++) {
        int vt = (int)(((uint32_t)from + k) % GFX_MAX_VTS);
        if (g_vts[vt]) {
            Activate(vt);
            return;
        }
    }
}

static void FinishSwitch(void)
{
    int old = g_active;
    int to = g_switch_to;
    g_switch_to = NO_VT;
    CancelLoopTimer(&g_loop, &g_switch_timer);
    SetVsync(false);
    if (g_vts[to])
        Activate(to);
    else if (old != NO_VT && g_vts[old])
        Activate(old);
    else
        ActivateNext(old != NO_VT ? old : 0);
}

static void OnSwitchTimeout(void *ctx)
{
    (void)ctx;
    if (g_switch_to == NO_VT)
        return;
    LOG_WARN(LOG_TAG, "vt%d did not release the display in time", g_active + 1);
    FinishSwitch();
}

Err StartSwitch(uint32_t vt)
{
    if (vt >= GFX_MAX_VTS || !g_vts[vt])
        return ERR_NOENT;
    if (g_switch_to != NO_VT)
        return ERR_BUSY;
    if ((int)vt == g_active)
        return ZUZU_OK;
    if (g_active == NO_VT) {
        Activate((int)vt);
        return ZUZU_OK;
    }
    g_switch_to = (int)vt;
    SetLoopTimer(&g_loop, &g_switch_timer, GFX_SWITCH_TIMEOUT_MS, OnSwitchTimeout, NULL);
    ClientSignal(g_active, GFX_EVT_DEACTIVATE);
    return ZUZU_OK;
}

/** @brief Takes a client off its VT and gives the screen to another one. */
static void DropClient(int vt)
{
    g_vts[vt] = NULL;
    if (vt == g_switch_to) {
        g_switch_to = NO_VT;
        CancelLoopTimer(&g_loop, &g_switch_timer);
        ClientSignal(g_active, GFX_EVT_ACTIVATE);
    }
    if (vt != g_active)
        return;
    if (g_switch_to != NO_VT) {
        FinishSwitch();
    } else {
        SetVsync(false);
        ActivateNext(vt);
    }
}

/* ---- clients ---- */

static Err OnClientStart(Request *r, const void *msg)
{
    (void)msg;
    if (!g_disp.session)
        return ERR_NOENT;
    int vt = 0;
    while (vt < (int)GFX_MAX_VTS && g_vts[vt])
        vt++;
    if (vt == (int)GFX_MAX_VTS)
        return ERR_BUSY;

    Client *c = r->session->state;
    *c = (Client){.session = r->session, .shm = r->session->shm.ptr, .vt = vt};
    c->shm->events = 0;
    InitInputWriter(&c->input, &c->shm->input);
    g_vts[vt] = c;
    if (g_active == NO_VT && g_switch_to == NO_VT)
        Activate(vt);

    GfxInfo info = {.vt = (uint32_t)vt + 1U, .active = vt == g_active, .mode = g_disp.mode};
    Err rc = ReplyWithHandle(r, &info, sizeof(info), g_disp.fb, PERM_MAP | PERM_WRITE);
    if (rc != ZUZU_OK)
        DropClient(vt);
    return rc;
}

static void OnClientGone(Session *s)
{
    const Client *c = s->state;
    if (g_vts[c->vt] == c)
        DropClient(c->vt);
}

static Err OnInfo(Request *r, const void *msg)
{
    (void)msg;
    if (!g_disp.session)
        return ERR_NOENT;
    GfxInfo info = {.vt = (uint32_t)(g_active + 1), .mode = g_disp.mode};
    return ReplyMessage(r, &info, sizeof(info));
}

static Err OnSwitch(Request *r, const void *msg)
{
    (void)r;
    const GfxArgRequest *req = msg;
    return StartSwitch(req->arg - 1U);
}

/** @brief Whether the caller owns the screen right now. */
static bool IsActive(const Request *r)
{
    const Client *c = r->session->state;
    return g_disp.session && g_vts[c->vt] == c && c->vt == g_active && g_switch_to == NO_VT;
}

static Err OnFlip(Request *r, const void *msg)
{
    const GfxArgRequest *req = msg;
    Client *c = r->session->state;
    if (!IsActive(r))
        return ERR_BUSY;
    if (req->arg >= g_disp.mode.images)
        return ERR_BADARG;
    if (g_disp.flip_pending)
        return ERR_BUSY;
    c->image = req->arg;
    DoFlip(req->arg, false);
    return ZUZU_OK;
}

static Err OnVsync(Request *r, const void *msg)
{
    const GfxArgRequest *req = msg;
    if (!IsActive(r))
        return ERR_BUSY;
    SetVsync(req->arg != 0);
    return ZUZU_OK;
}

static Err OnDeactivated(Request *r, const void *msg)
{
    (void)msg;
    const Client *c = r->session->state;
    if (g_vts[c->vt] == c && c->vt == g_active && g_switch_to != NO_VT)
        FinishSwitch();
    return ZUZU_OK;
}

static const Op kOps[] = {
    {GFX_INFO, sizeof(ProtoRequest), 0, OnInfo},
    {GFX_SWITCH, sizeof(GfxArgRequest), 0, OnSwitch},
    {GFX_FLIP, sizeof(GfxArgRequest), OP_SESSION, OnFlip},
    {GFX_VSYNC, sizeof(GfxArgRequest), OP_SESSION, OnVsync},
    {GFX_DEACTIVATED, sizeof(ProtoRequest), OP_SESSION, OnDeactivated},
};

static const SessionClass kClients = {
    .state_size = sizeof(Client),
    .max = GFX_MAX_VTS,
    .shm_min = sizeof(GfxShm),
    .shm_max = 4096,
    .start_min_len = sizeof(ProtoRequest),
    .on_start = OnClientStart,
    .on_close = OnClientGone,
};

/* ---- driver sessions ---- */

static bool ModeIsSane(const GfxMode *m)
{
    return m->images >= 1 && m->images <= MAX_IMAGES && m->image_size > 0 &&
           m->image_size % 4096U == 0 && m->image_size <= SIZE_MAX / MAX_IMAGES && m->width > 0 &&
           m->height > 0 && m->width <= MAX_PIXELS && m->height <= MAX_PIXELS &&
           m->stride <= m->image_size / m->height;
}

/** @brief Ends every client's session. */
static void DropClients(void)
{
    g_active = g_switch_to = NO_VT;
    for (uint32_t vt = 0; vt < GFX_MAX_VTS; vt++) {
        if (g_vts[vt])
            EndSession(g_vts[vt]->session);
        g_vts[vt] = NULL;
    }
}

static Err OnDriverStart(Request *r, const void *msg)
{
    const GfxDrvStartRequest *req = msg;
    bool keep = r->grant < 0;
    if (!ModeIsSane(&req->mode))
        return ERR_BADARG;
    if (keep) {
        if (g_disp.fb < 0 || memcmp(&g_disp.mode, &req->mode, sizeof(req->mode)) != 0)
            return ERR_BADARG;
    } else {
        size_t size = 0;
        TRY(QueryHandleSize(r->grant, &size));
        if (size < (size_t)req->mode.image_size * req->mode.images)
            return ERR_BADARG;
        DropClients();
        CloseHandle(&g_disp.fb);
    }
    g_disp = (Display){.session = r->session,
                       .shm = r->session->shm.ptr,
                       .mode = req->mode,
                       .fb = g_disp.fb,
                       .want = NO_IMAGE};
    if (!keep)
        TakeRequestHandle(r, &g_disp.fb);
    LOG_INFO(LOG_TAG, "display up: %ux%u, %u image(s)", (unsigned)g_disp.mode.width,
             (unsigned)g_disp.mode.height, (unsigned)g_disp.mode.images);
    if (keep && g_active != NO_VT)
        Activate(g_active);
    return ZUZU_OK;
}

static void OnDriverGone(Session *s)
{
    if (s != g_disp.session)
        return;
    LOG_INFO(LOG_TAG, "display driver gone");
    CancelLoopTimer(&g_loop, &g_switch_timer);
    if (g_switch_to != NO_VT)
        g_active = g_switch_to;
    g_switch_to = NO_VT;
    g_disp.session = NULL;
    g_disp.shm = NULL;
}

static void OnDriverBell(Session *s)
{
    (void)s;
    uint32_t events = 0;
    uint32_t ack = __atomic_load_n(&g_disp.shm->flip_ack, __ATOMIC_ACQUIRE);
    if (g_disp.flip_pending && ack == g_disp.flip_sent) {
        g_disp.flip_pending = false;
        g_disp.shown = g_disp.flip_target;
        if (!g_disp.flip_quiet)
            events |= GFX_EVT_FLIPPED;
        if (g_disp.want != NO_IMAGE)
            ShowImage(g_disp.want);
    }
    uint32_t vsync = g_disp.shm->vsync_seq;
    if (vsync != g_disp.vsync_seen) {
        g_disp.vsync_seen = vsync;
        events |= GFX_EVT_VSYNC;
    }
    if (events && g_switch_to == NO_VT)
        ClientSignal(g_active, events);
}

static const Op kDriverOps[] = {
    {INPUT_PUSH, offsetof(InputPushRequest, ev), 0, OnInputPush},
};

static const SessionClass kDrivers = {
    .state_size = 0,
    .max = 1,
    .shm_min = sizeof(GfxDrvShm),
    .shm_max = 4096,
    .start_min_len = sizeof(GfxDrvStartRequest),
    .on_start = OnDriverStart,
    .on_bell = OnDriverBell,
    .on_close = OnDriverGone,
};

static Err Start(void)
{
    static Server clients;
    static Server drivers;
    TRY(InitLoop(&g_loop));
    TRY(StartServer(&drivers, &g_loop,
                    &(ServerSpec){.name = GFXDRV_SERVICE,
                                  .ops = kDriverOps,
                                  .op_count = OP_COUNT(kDriverOps),
                                  .sessions = &kDrivers}));
    return StartServer(
        &clients, &g_loop,
        &(ServerSpec){
            .name = GFX_SERVICE, .ops = kOps, .op_count = OP_COUNT(kOps), .sessions = &kClients});
}

int main(void)
{
    Err rc = Start();
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "cannot start: %s", StrToError(rc));
        return rc;
    }
    LOG_INFO(LOG_TAG, "serving " GFX_SERVICE);
    return RunLoop(&g_loop);
}
