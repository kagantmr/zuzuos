#include "genet.h"
#include "netd.h"
#include <util/log.h>
#include <zuzu/uptime.h>

/** @brief Stop DMA and restart both rings, dropping frames still queued for transmit. */
static void RestartRings(void)
{
    if (DmaStop() == ZUZU_OK) {
        GenetRxRingStart();
        GenetTxRingStart();
    }
}

static Loop g_loop;
static LoopTimer g_rx_timer;
static LoopTimer g_poll_timer;

/** @brief Pass received frames on, and come back at once if the budget ran out. */
static void ServiceRx(void *ctx)
{
    (void)ctx;
    if (NetdRx())
        SetLoopTimer(&g_loop, &g_rx_timer, 0, ServiceRx, NULL);
}

/** @brief Send what netd queued; if the ring fills up, wait for the hardware to finish a frame. */
static void ServiceTx(void)
{
    GenetTxReclaim();
    if (NetdTx() == ERR_BUSY)
        GenetIrqEnable(TXDMA_MBDONE);
}

static void OnNetd(void *ctx)
{
    (void)ctx;
    NetdApplyFilter();
    ServiceTx();
}

static void OnIrq(Device *dev, void *ctx)
{
    (void)dev;
    uint32_t stat = GenetIrqAck();
    if (stat & TBUF_UNDERRUN)
        g_genet.tx_underruns++;
    if (stat & RBUF_OVERFLOW)
        g_genet.rx_overflows++;
    if (stat & ~(RXDMA_MBDONE | TXDMA_MBDONE | TBUF_UNDERRUN | RBUF_OVERFLOW))
        g_genet.irq_other++;
    if (stat & RXDMA_MBDONE)
        ServiceRx(ctx);
    if (stat & TXDMA_MBDONE) {
        GenetIrqDisable(TXDMA_MBDONE);
        ServiceTx();
    }
}

/** @brief Every GENET_LINK_POLL_MS: follow the link, unstick the ring and publish the counters. */
static void OnPoll(void *ctx)
{
    GenetTxReclaim();
    bool was_up = g_genet.link_up;
    PhyPollLink();
    if (g_genet.link_up != was_up) {
        if (!g_genet.link_up)
            RestartRings();
        NetdReportLink();
    }
    if (GenetTxStuck(GetUptimeMs()))
        RestartRings();
    NetdSyncStats();
    SetLoopTimer(&g_loop, &g_poll_timer, GENET_LINK_POLL_MS, OnPoll, ctx);
}

/** @brief Bring up the hardware and register with netd. */
static Err Start(void)
{
    TRY(InitLoop(&g_loop));
    TRY(MapRegs());
    TRY(CheckRev());
    TRY(GetMac());
    TRY(DmaStop());
    TRY(DmaReclaim());
    g_genet.intrl2_0->mask_set = GENET_IRQ_ALL;
    g_genet.intrl2_0->clear = GENET_IRQ_ALL;

    ExtPowerUp();
    UmacReset();
    WriteMac();

    TRY(PhyStartAutoNeg());
    TRY(GenetTxInit());
    TRY(GenetRxInit());
    TRY(ConnectToNetd(&g_loop, OnNetd));
    NetdInitFilter();
    TRY(SetDeviceIrqHandler(&g_genet.dev, &g_loop, OnIrq, NULL));
    GenetIrqEnable(RXDMA_MBDONE | TBUF_UNDERRUN | RBUF_OVERFLOW);
    OnPoll(NULL);
    return ZUZU_OK;
}

int main(void)
{
    Err rc = Start();
    if (rc == ZUZU_OK) {
        LOG_INFO(LOG_TAG, "Ready");
        rc = RunLoop(&g_loop);
    }
    LOG_ERROR(LOG_TAG, "stopped: %s", StrToError(rc));
    GenetShutdown();
    return rc;
}
