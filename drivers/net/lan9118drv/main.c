#include "lan9118.h"
#include <driver/device.h>
#include <net/nic.h>
#include <string.h>
#include <util/log.h>

#define LOG_TAG "lan9118drv"

static volatile Lan9118Mmio *nic;
static uint8_t mac[NIC_MAC_LEN];
static uint16_t tx_tag;
static NicDrv g_netd;
static volatile uint32_t *nic_stats;

static void NicTxFrame(const NicFrame *f)
{
    if ((nic->tx_fifo_inf & 0xFFFFU) < (f->len + 8U)) { // +8 for the two command words
        nic_stats[NIC_STAT_TX_DROPS]++;
        return; // tx FIFO full
    }
    uint32_t cmd_a =
        (1u << 13) | (1u << 12) | (f->len & 0x7FF); // first, last, do not interrupt, length
    uint32_t cmd_b = ((uint32_t)tx_tag << 16) | (f->len & 0x7FF);
    tx_tag++;
    nic->tx_data_fifo_port = cmd_a;
    nic->tx_data_fifo_port = cmd_b;
    for (size_t i = 0; i < ((size_t)(f->len + 3) / 4); i++) {
        nic->tx_data_fifo_port = ((const uint32_t *)f->data)[i];
    }
    nic_stats[NIC_STAT_TX_PACKETS]++;
}

static inline uint32_t MacCsrRead(uint8_t index)
{
    // write index with read bit
    while (nic->mac_csr_cmd & MAC_CSR_CMD_BUSY)
        ;
    nic->mac_csr_cmd = MAC_CSR_CMD_BUSY | MAC_CSR_CMD_RNW | (index & MAC_CSR_CMD_ADDR_MASK);

    // wait for read to complete
    while (nic->mac_csr_cmd & MAC_CSR_CMD_BUSY)
        ;
    return nic->mac_csr_data;
}

static inline void MacCsrWrite(uint8_t index, uint32_t value)
{
    // write index with write bit
    while (nic->mac_csr_cmd & MAC_CSR_CMD_BUSY)
        ;
    nic->mac_csr_data = value;
    nic->mac_csr_cmd = MAC_CSR_CMD_BUSY | (index & MAC_CSR_CMD_ADDR_MASK);

    // wait for write to complete
    while (nic->mac_csr_cmd & MAC_CSR_CMD_BUSY)
        ;
}

static Err Lan9118Setup(void)
{
    if (nic->byte_test != BYTE_TEST_VALUE) {
        LOG_ERROR(LOG_TAG, "byte test failed (0x%08X instead of 0x%08x)", nic->byte_test,
                  BYTE_TEST_VALUE);
        return ERR_MALFORMED;
    }

    nic->hw_cfg |= HW_CFG_SRST;
    while (nic->hw_cfg & HW_CFG_SRST)
        ; // poll until clear
    nic->hw_cfg |= HW_CFG_MBO;

    // read MAC addr
    uint32_t lo = MacCsrRead(MAC_CSR_ADDRL);
    uint32_t hi = MacCsrRead(MAC_CSR_ADDRH);
    mac[0] = (lo >> 0) & 0xFF;
    mac[1] = (lo >> 8) & 0xFF;
    mac[2] = (lo >> 16) & 0xFF;
    mac[3] = (lo >> 24) & 0xFF;
    mac[4] = (hi >> 0) & 0xFF;
    mac[5] = (hi >> 8) & 0xFF;

    if (nic->tx_cfg & TX_CFG_STOP_TX) {
        LOG_ERROR(LOG_TAG, "TX is stopped");
        return ERR_SYSDOWN;
    }

    nic->tx_cfg |= TX_CFG_TXS_DUMP | TX_CFG_TXD_DUMP;
    while ((nic->tx_cfg & (TX_CFG_TXS_DUMP | TX_CFG_TXD_DUMP)))
        ;
    nic->rx_cfg |= RX_CFG_RX_DUMP;
    while (nic->rx_cfg & RX_CFG_RX_DUMP)
        ;
    nic->tx_cfg |= TX_CFG_TX_ON;

    uint32_t mac_cr = MacCsrRead(MAC_CSR_MAC_CR);
    MacCsrWrite(MAC_CSR_MAC_CR, mac_cr | MAC_CR_RXEN | MAC_CR_TXEN);

    LOG_INFO(LOG_TAG, "NIC setup OK");

    return ZUZU_OK;
}

/** @brief Throws away the @p len byte packet at the head of the rx FIFO. */
static void SkipPacket(uint32_t len)
{
    for (uint32_t i = 0; i < (len + 3) / 4; i++)
        (void)nic->rx_data_fifo_port;
}

static void OnIrq(Device *dev, void *ctx)
{
    (void)dev;
    (void)ctx;
    nic_stats[NIC_STAT_IRQ]++;
    uint32_t sts = nic->int_sts;
    nic->int_sts = sts; // write back to clear R/WC bits
    if (!(sts & INT_RSFL))
        return;

    while ((nic->rx_fifo_inf >> 16) & 0xFF) {
        static _Alignas(4) uint8_t buf[NIC_FRAME_SIZE];
        uint32_t rx_sts = nic->rx_status_fifo_port;
        uint32_t len = (rx_sts >> 16) & 0x3FFF;
        if (rx_sts & (1U << 15)) {
            nic_stats[NIC_STAT_RX_ERRORS]++;
            SkipPacket(len);
        } else if (len > sizeof(buf)) {
            nic_stats[NIC_STAT_RX_OVERSIZE]++;
            SkipPacket(len);
        } else {
            for (uint32_t i = 0; i < (len + 3) / 4; i++)
                ((uint32_t *)buf)[i] = nic->rx_data_fifo_port;
            PushNicFrame(&g_netd, buf, len);
        }
    }
    FlushNicFrames(&g_netd);
}

static void OnNetd(void *ctx)
{
    (void)ctx;
    const NicFrame *f;
    while ((f = PeekPacket(&g_netd.shm->tx)) != NULL) {
        NicTxFrame(f);
        ConsumePacket(&g_netd.shm->tx);
    }

    while ((nic->tx_fifo_inf >> 16) & 0xFF)
        (void)nic->tx_status_fifo_port;
}

static Err Start(Loop *loop, Device *dev)
{
    static const char *const compat[] = {"smsc,lan9118"};
    TRY(InitLoop(loop));
    TRY(OpenDevice(dev, compat, 1));
    nic = dev->regs;
    TRY(Lan9118Setup());

    NicDrvSpec spec = {.type = NIC_TYPE_ETH, .loop = loop, .on_bell = OnNetd};
    memcpy(spec.mac, mac, sizeof(spec.mac));
    TRY(OpenNicDriver(&g_netd, &spec));
    nic_stats = g_netd.shm->stats.stat;
    LOG_INFO(LOG_TAG, "registered with netd as %s", g_netd.name);

    TRY(SetDeviceIrqHandler(dev, loop, OnIrq, NULL));
    nic->irq_cfg = IRQ_CFG_IRQ_EN | IRQ_CFG_IRQ_POL | IRQ_CFG_IRQ_TYPE;
    nic->int_en = INT_RSFL;
    return ZUZU_OK;
}

int main(void)
{
    static Loop loop;
    static Device dev;
    Err rc = Start(&loop, &dev);
    if (rc == ZUZU_OK)
        rc = RunLoop(&loop);
    LOG_ERROR(LOG_TAG, "stopped: %s", StrToError(rc));
    return rc;
}
