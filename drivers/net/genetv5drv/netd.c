#include "netd.h"
#include "genet.h"
#include <string.h>
#include <util/log.h>

static NicDrv g_netd;

Err ConnectToNetd(Loop *loop, LoopFn on_bell)
{
    NicDrvSpec spec = {
        .type = NIC_TYPE_ETH, .link_down = !g_genet.link_up, .loop = loop, .on_bell = on_bell};
    memcpy(spec.mac, g_genet.mac, sizeof(spec.mac));
    TRY(NicDrvOpen(&g_netd, &spec));
    LOG_INFO(LOG_TAG, "registered with netd as %s", g_netd.name);
    return ZUZU_OK;
}

static void PushFrame(const uint8_t *frame, uint32_t len) { NicDrvPush(&g_netd, frame, len); }

bool NetdRx(void)
{
    bool more = GenetRxPoll(PushFrame);
    NicDrvFlush(&g_netd);
    return more;
}

Err NetdTx(void)
{
    NicFrame *f;
    while ((f = PacketRingPeek(&g_netd.shm->tx)) != NULL) {
        Err rc = GenetTx(f->data, f->len);
        if (rc == ERR_BUSY)
            return ERR_BUSY;
        if (rc != ZUZU_OK)
            g_netd.shm->stats.stat[NIC_STAT_TX_DROPS]++;
        PacketRingConsume(&g_netd.shm->tx);
    }
    return ZUZU_OK;
}

void NetdSyncStats(void)
{
    volatile uint32_t *nic_stats = g_netd.shm->stats.stat;
    nic_stats[NIC_STAT_IRQ] = g_genet.irqs;
    nic_stats[NIC_STAT_TX_PACKETS] = g_genet.tx_completed;
    nic_stats[NIC_STAT_TX_TIMEOUTS] = g_genet.tx_timeouts;
    nic_stats[NIC_STAT_RX_OVERFLOWS] = g_genet.rx_overflows;
    nic_stats[NIC_STAT_TX_UNDERRUNS] = g_genet.tx_underruns;
    nic_stats[NIC_STAT_IRQ_OTHER] = g_genet.irq_other;
    nic_stats[NIC_STAT_RX_ERRORS] = g_genet.rx_errors;
    nic_stats[NIC_STAT_MAC_RX_BYTES] = MibRead(MIB_RX_BYTES);
    nic_stats[NIC_STAT_MAC_TX_BYTES] = MibRead(MIB_TX_BYTES);
    nic_stats[NIC_STAT_MAC_RX_FCS] = MibRead(MIB_RX_FCS);
    nic_stats[NIC_STAT_MAC_RX_ALIGN] = MibRead(MIB_RX_ALIGN);
    nic_stats[NIC_STAT_MAC_RX_RUNT] = MibRead(MIB_RX_RUNT);
    nic_stats[NIC_STAT_MAC_RX_OVERSIZE] = MibRead(MIB_RX_OVERSIZE);
}

void NetdReportLink(void) { NicDrvSetLink(&g_netd, g_genet.link_up); }

/** @brief Write one MAC into MDF slot @p slot and return its enable bit. */
static uint32_t MdfSet(uint32_t slot, const uint8_t *mac)
{
    g_genet.umac->mdf_addr[slot * 2] = ((uint32_t)mac[0] << 8) | mac[1];
    g_genet.umac->mdf_addr[slot * 2 + 1] =
        ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) | ((uint32_t)mac[4] << 8) | mac[5];
    return 1u << (MDF_SLOTS - 1 - slot);
}

/** @brief Program the MAC address filter and promiscuous mode. */
static void SetFilter(const NicFilter *filter)
{
    uint32_t cmd = g_genet.umac->cmd;
    if (filter->flags & (NIC_FILTER_PROMISC | NIC_FILTER_ALLMULTI)) {
        g_genet.umac->mdf_ctrl = 0;
        g_genet.umac->cmd = cmd | CMD_PROMISC;
        return;
    }

    static const uint8_t bcast[NIC_MAC_LEN] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    uint32_t enable = MdfSet(0, bcast);
    enable |= MdfSet(1, g_genet.mac);
    for (uint32_t i = 0; i < filter->mcast_count; i++)
        enable |= MdfSet(i + 2, filter->mcast[i]);
    g_genet.umac->mdf_ctrl = enable;
    g_genet.umac->cmd = cmd & ~CMD_PROMISC;
}

void NetdInitFilter(void) { SetFilter(&(NicFilter){0}); }

void NetdApplyFilter(void)
{
    NicFilter filter;
    if (NicDrvFilter(&g_netd, &filter))
        SetFilter(&filter);
}
