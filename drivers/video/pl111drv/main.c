/**
 * @file
 * @brief PL111 display driver.
 */

#include "pl111drv.h"
#include <driver/device.h>
#include <gfx/driver.h>
#include <string.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "pl111drv"
#include <util/log.h>

static const Pl111Mode kMode = {
    .width = 1024,
    .height = 768,
    .hfp = 16,
    .hsw = 96,
    .hbp = 48,
    .vfp = 10,
    .vsw = 2,
    .vbp = 33,
};

static Device g_dev;
static volatile Pl111Mmio *pl111;
static DmaBuf g_fb;
static bool g_fb_kept;
static uint32_t g_images;
static uint32_t g_image_size;
static bool g_scanout_on;
static GfxDrv g_gfx;
static Loop g_loop;
static uint32_t g_applied_seq;
static bool g_flip_pending;
static bool g_vsync_on;

static Err AllocFramebuffer(void)
{
    g_image_size = (kMode.width * kMode.height * (PL111_BPP / 8U) + 4095U) & ~4095U;
    Err rc = ERR_NOMEM;
    for (g_images = FB_MAX_BUFFERS; g_images >= 1; g_images--) {
        size_t size = (size_t)g_image_size * g_images;
        rc = AdoptDmaBuffer(&g_fb, &g_dev, size, DMA_TO_DEVICE);
        g_fb_kept = rc == ZUZU_OK;
        if (rc != ZUZU_OK)
            rc = CreateDmaBuffer(&g_fb, &g_dev, size, DMA_TO_DEVICE, false);
        if (rc == ZUZU_OK)
            break;
    }
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "no framebuffer: %s", StrToError(rc));
        return rc;
    }
    if (!g_fb_kept)
        memset(g_fb.shm.ptr, 0, g_fb.shm.size);
    LOG_INFO(LOG_TAG, "%u x %u, %u image(s) at bus address %x", kMode.width, kMode.height,
             (unsigned)g_images, (unsigned)g_fb.bus);
    return ZUZU_OK;
}

static Err Pl111Setup(void)
{
    uint32_t part = (pl111->periph_id[0] & 0xFF) | ((pl111->periph_id[1] & 0xF) << 8);
    uint32_t magic = (pl111->pcell_id[0] & 0xFF) | ((pl111->pcell_id[1] & 0xFF) << 8) |
                     ((pl111->pcell_id[2] & 0xFF) << 16) |
                     ((uint32_t)(pl111->pcell_id[3] & 0xFF) << 24);
    if (magic != PL111_PCELL_MAGIC || part != PL111_PART_ID) {
        LOG_ERROR(LOG_TAG, "not a PL111: part %x magic %x", part, magic);
        return ERR_SYSDOWN;
    }

    TRY(AllocFramebuffer());

    pl111->imsc = 0;
    pl111->icr = PL111_INT_ALL;
    pl111->timing[0] = Pl111Timing0(&kMode);
    pl111->timing[1] = Pl111Timing1(&kMode);
    pl111->timing[2] = Pl111Timing2(&kMode);
    pl111->timing[3] = 0;
    pl111->upbase = (uint32_t)g_fb.bus;

    uint32_t control = PL111_CTRL_BPP_565 | PL111_CTRL_TFT | PL111_PIXEL_ORDER;
    pl111->control = control;
    pl111->control = control | PL111_CTRL_EN;
    g_scanout_on = true;
    Sleep(PL111_POWER_DELAY_MS);
    pl111->control = control | PL111_CTRL_EN | PL111_CTRL_PWR;

    LOG_INFO(LOG_TAG, "scanout running, UPCURR %x", pl111->upcurr);
    return ZUZU_OK;
}

static void Pl111Teardown(void)
{
    if (g_scanout_on) {
        pl111->imsc = 0;
        pl111->icr = PL111_INT_ALL;
        pl111->control &= ~PL111_CTRL_PWR;
        Sleep(PL111_POWER_DELAY_MS);
        pl111->control &= ~PL111_CTRL_EN;
        g_scanout_on = false;
    }
    FreeDmaBuffer(&g_fb);
}

static void UpdateIrqMask(void)
{
    uint32_t mask = 0;
    if (g_flip_pending)
        mask |= PL111_INT_LNBU;
    if (g_vsync_on)
        mask |= PL111_INT_VCOMP;
    pl111->imsc = mask;
}

static void RingGfx(void)
{
    if (NotifyDisplayDriver(&g_gfx) == ERR_DEAD)
        StopLoop(&g_loop, ERR_DEAD);
}

static void OnIrq(Device *dev, void *ctx)
{
    (void)dev;
    (void)ctx;
    uint32_t status = pl111->mis;
    pl111->icr = status;

    if (status & PL111_INT_LNBU) {
        g_flip_pending = false;
        g_gfx.shm->flip_ack = g_applied_seq;
    }
    if (status & PL111_INT_VCOMP)
        g_gfx.shm->vsync_seq++;
    if (status & PL111_INT_FUF)
        LOG_ERROR(LOG_TAG, "FIFO underflow");
    if (status & PL111_INT_MBERROR)
        LOG_ERROR(LOG_TAG, "bus error");

    UpdateIrqMask();
    if (status & (PL111_INT_LNBU | PL111_INT_VCOMP))
        RingGfx();
}

static void OnBell(void *ctx)
{
    (void)ctx;
    GfxDrvShm *shm = g_gfx.shm;
    bool want_vsync = shm->vsync_on != 0;
    if (want_vsync != g_vsync_on) {
        g_vsync_on = want_vsync;
        pl111->icr = PL111_INT_VCOMP;
        UpdateIrqMask();
    }

    uint32_t seq = __atomic_load_n(&shm->flip_seq, __ATOMIC_ACQUIRE);
    if (seq == g_applied_seq || g_flip_pending)
        return;
    uint32_t index = shm->flip_index;
    g_applied_seq = seq;
    if (index >= g_images) {
        shm->flip_ack = seq;
        RingGfx();
        return;
    }
    g_flip_pending = true;
    pl111->icr = PL111_INT_LNBU;
    pl111->upbase = (uint32_t)(g_fb.bus + ((uintptr_t)index * g_image_size));
    UpdateIrqMask();
}

static Err Start(void)
{
    static const char *const kCompat[] = {"arm,pl111"};
    TRY(InitLoop(&g_loop));
    TRY(OpenDevice(&g_dev, kCompat, 1));
    pl111 = (volatile Pl111Mmio *)g_dev.regs;
    TRY(Pl111Setup());
    TRY(OpenDisplayDriver(&g_gfx, &(GfxDrvSpec){.mode = {.width = kMode.width,
                                                         .height = kMode.height,
                                                         .stride = kMode.width * (PL111_BPP / 8U),
                                                         .format = GFX_FMT_RGB565,
                                                         .images = g_images,
                                                         .image_size = g_image_size},
                                                .fb = g_fb_kept ? HANDLE_NONE : g_fb.shm.mem,
                                                .loop = &g_loop,
                                                .on_bell = OnBell}));
    TRY(SetDeviceIrqHandler(&g_dev, &g_loop, OnIrq, NULL));
    OnBell(NULL);
    return ZUZU_OK;
}

int main(void)
{
    Err rc = Start();
    if (rc == ZUZU_OK) {
        LOG_INFO(LOG_TAG, "connected to gfxsvc");
        rc = RunLoop(&g_loop);
    }
    LOG_ERROR(LOG_TAG, "stopping: %s", StrToError(rc));
    CloseDisplayDriver(&g_gfx);
    Pl111Teardown();
    return rc;
}
