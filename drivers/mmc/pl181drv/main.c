#include "pl181drv.h"
#include <block/server.h>
#include <driver/device.h>
#include <stdbool.h>
#include <stdint.h>
#include <util/udbg.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "pl181drv"
#define LOG_INFO(tag, fmt, ...) UserspaceDebugLog(tag ": " fmt, ##__VA_ARGS__)
#define LOG_WARN(tag, fmt, ...) UserspaceDebugLog(tag ": " fmt, ##__VA_ARGS__)
#define LOG_ERROR(tag, fmt, ...) UserspaceDebugLog(tag ": " fmt, ##__VA_ARGS__)

#define POLL_MS 10 /* bits are hints: STATUS is re-checked at least this often */
#define XFER_TIMEOUT_POLLS 500
#define BUF_SIZE 65536u

static Pl181Mmio *pl181;
static bool is_sdhc;

static Device g_dev;
static Shm g_buf;

static void Pl181BusySpin(uint32_t n)
{
    volatile uint32_t i;
    for (i = 0; i < n; i++)
        __asm__ volatile("nop");
}

static int Pl181IssueCmd(uint32_t cmd, uint32_t arg, uint32_t flags)
{
    const uint32_t clear_mask = MCI_CMDCRCFAIL | MCI_CMDTIMEOUT | MCI_CMDSENT | MCI_CMDRESPEND |
                                MCI_DATAEND | MCI_DATABLOCKEND;
    pl181->CLEAR = clear_mask;
    pl181->ARGUMENT = arg;
    pl181->COMMAND = (cmd & 0x3F) | flags | MCI_CMD_ENABLE;

    uint32_t wait = (flags & MCI_CMD_RESPONSE) ? MCI_CMDRESPEND : MCI_CMDSENT;
    uint32_t attempts = 2000;

    while (attempts--) {
        uint32_t s = pl181->STATUS;
        if (s & wait) {
            pl181->CLEAR = s & wait;
            return 0;
        }
        if (s & MCI_CMDTIMEOUT) {
            LOG_WARN(LOG_TAG, "CMD%u timeout", cmd);
            return -1;
        }
        if ((flags & MCI_CMD_RESPONSE) && (s & MCI_CMDCRCFAIL)) {
            LOG_WARN(LOG_TAG, "CMD%u CRC fail", cmd);
            return -1;
        }
        Pl181BusySpin(200);
    }

    LOG_WARN(LOG_TAG, "CMD%u poll timeout", cmd);
    return -1;
}

static int Pl181Setup(void)
{
    bool is_v2;

    pl181->MASK[0] = 0;
    for (uint32_t i = 0; i < MCI_BLOCK_WORDS && (pl181->STATUS & MCI_RXDATAAVLBL); i++)
        (void)pl181->FIFO;
    pl181->DATACTRL = 0;
    pl181->CLEAR = 0xFFFFFFFF;

    pl181->POWER = MCI_POWER_UP | MCI_POWER_OPENDRAIN;
    pl181->CLOCK = (1U << 8) | 0x1D; /* enable, ~400 kHz */
    Pl181BusySpin(1000000);
    pl181->POWER = MCI_POWER_ON | MCI_POWER_OPENDRAIN;
    Pl181BusySpin(500000);

    /* CMD0: reset */
    if (Pl181IssueCmd(0, 0, 0) < 0)
        return -1;

    /* CMD8: interface condition; distinguishes v1 from v2 */
    if (Pl181IssueCmd(8, 0x000001AA, MCI_CMD_RESPONSE) == 0) {
        if ((pl181->RESPONSE[0] & 0xFFF) != 0x1AA) {
            LOG_ERROR(LOG_TAG, "voltage mismatch");
            return -1;
        }
        is_v2 = true;
    } else {
        is_v2 = false;
    }

    /* ACMD41: card power-up; loop until busy bit clears */
    uint32_t acmd41_arg = 0x00FF8000;
    if (is_v2)
        acmd41_arg |= (1U << 30); /* request SDHC */

    uint32_t ocr = 0;
    for (int retries = 1000; retries > 0; retries--) {
        if (Pl181IssueCmd(55, 0, MCI_CMD_RESPONSE) < 0)
            return -1;
        if (Pl181IssueCmd(41, acmd41_arg, MCI_CMD_RESPONSE) < 0)
            return -1;
        ocr = pl181->RESPONSE[0];
        if (ocr & (1U << 31))
            break;
        Pl181BusySpin(50000);
    }

    if (!(ocr & (1U << 31))) {
        LOG_ERROR(LOG_TAG, "card init timeout");
        return -1;
    }

    is_sdhc = (ocr & (1U << 30)) != 0;

    /* CMD2 - CID (required to advance card state machine) */
    if (Pl181IssueCmd(2, 0, MCI_CMD_RESPONSE | MCI_CMD_LONGRESP) < 0)
        return -1;

    /* CMD3 - get RCA */
    if (Pl181IssueCmd(3, 0, MCI_CMD_RESPONSE) < 0)
        return -1;
    uint32_t rca = pl181->RESPONSE[0] >> 16;

    /* CMD7 - select card → transfer state */
    if (Pl181IssueCmd(7, rca << 16, MCI_CMD_RESPONSE) < 0)
        return -1;

    LOG_INFO(LOG_TAG, "card ready, SDHC=%d", is_sdhc);

    /* switch to transfer-speed clock */
    pl181->CLOCK = (1U << 8) | 0x2; /* enable, ~25 MHz */
    Pl181BusySpin(100000);

    return 0;
}

static int WaitForIrq(uint32_t done_mask)
{
    for (uint32_t polls = 0; polls < XFER_TIMEOUT_POLLS; polls++) {
        if (pl181->STATUS & done_mask)
            return 0;
        WaitDeviceIrq(&g_dev, POLL_MS);
    }
    return -1;
}

static int Pl181ReadBlk(uint32_t block_num, uint32_t *buf)
{
    uint32_t addr = is_sdhc ? block_num : block_num * MCI_BLOCK_SIZE;

    /* arm interrupt mask before touching DATACTRL */
    pl181->MASK[0] = MCI_DATAEND | MCI_DATACRCFAIL | MCI_DATATIMEOUT | MCI_RXOVERRUN;

    pl181->DATATIMER = 0xFFFFFFFF;
    pl181->DATALENGTH = MCI_BLOCK_SIZE;

    /* CMD17 - single block read (response required) */
    if (Pl181IssueCmd(17, addr, MCI_CMD_RESPONSE) < 0) {
        pl181->MASK[0] = 0;
        return ERR_IO;
    }

    /* enable data path, card starts sending immediately */
    pl181->DATACTRL = MCI_DATACTRL_READ;

    /* sleep until MCI IRQ fires on DATAEND (or error) */
    if (WaitForIrq(MCI_DATAEND | MCI_DATACRCFAIL | MCI_DATATIMEOUT | MCI_RXOVERRUN) < 0) {
        LOG_ERROR(LOG_TAG, "read timed out waiting for the controller");
        pl181->CLEAR = 0xFFFFFFFF;
        pl181->MASK[0] = 0;
        RearmDevice(&g_dev);
        pl181->DATACTRL = 0;
        return ERR_IO;
    }

    uint32_t status = pl181->STATUS;

    /* check for transfer errors before draining */
    if (status & (MCI_DATACRCFAIL | MCI_DATATIMEOUT | MCI_RXOVERRUN)) {
        LOG_ERROR(LOG_TAG, "read error STATUS=0x%08x", status);
        pl181->CLEAR = 0xFFFFFFFF;
        pl181->MASK[0] = 0;
        RearmDevice(&g_dev);
        return ERR_IO;
    }

    /* drain all 128 words - FIFO holds everything by the time we wake */
    for (uint32_t i = 0; i < MCI_BLOCK_WORDS; i++) {
        while (!(pl181->STATUS & MCI_RXDATAAVLBL))
            ;
        buf[i] = pl181->FIFO;
    }

    pl181->CLEAR = 0xFFFFFFFF;
    pl181->MASK[0] = 0;
    RearmDevice(&g_dev);
    pl181->DATACTRL = 0; /* disable data path before next transfer */
    return ZUZU_OK;
}

static int Pl181WriteBlk(uint32_t block_num, const uint32_t *buf)
{
    uint32_t addr = is_sdhc ? block_num : block_num * MCI_BLOCK_SIZE;

    pl181->MASK[0] = MCI_DATAEND | MCI_DATACRCFAIL | MCI_DATATIMEOUT | MCI_TXUNDERRUN;

    pl181->DATATIMER = 0xFFFFFFFF;
    pl181->DATALENGTH = MCI_BLOCK_SIZE;
    pl181->DATACTRL = MCI_DATACTRL_WRITE;

    /* CMD24 - single block write */
    if (Pl181IssueCmd(24, addr, MCI_CMD_RESPONSE) < 0) {
        pl181->MASK[0] = 0;
        return ERR_IO;
    }

    /* push 128 words into FIFO, pacing on TXFIFOEMPTY */
    for (uint32_t i = 0; i < MCI_BLOCK_WORDS; i++) {
        while (!(pl181->STATUS & MCI_TXFIFOEMPTY))
            ;
        pl181->FIFO = buf[i];
    }

    /* sleep until card confirms block received */
    int waited = WaitForIrq(MCI_DATAEND | MCI_DATACRCFAIL | MCI_DATATIMEOUT | MCI_TXUNDERRUN);

    uint32_t status = pl181->STATUS;

    pl181->CLEAR = 0xFFFFFFFF;
    pl181->MASK[0] = 0;
    RearmDevice(&g_dev);

    if (waited < 0 || (status & (MCI_DATACRCFAIL | MCI_DATATIMEOUT | MCI_TXUNDERRUN))) {
        LOG_ERROR(LOG_TAG, "write error STATUS=0x%08x", status);
        return ERR_IO;
    }

    return ZUZU_OK;
}

static Err Transfer(void *ctx, bool write, uint32_t lba, uint32_t count)
{
    (void)ctx;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t *buf = (uint32_t *)g_buf.ptr + (i * MCI_BLOCK_WORDS);
        TRY(write ? Pl181WriteBlk(lba + i, buf) : Pl181ReadBlk(lba + i, buf));
    }
    return ZUZU_OK;
}

static Err Start(BlockServer *server, Loop *loop)
{
    static const char *const kCompat[] = {"arm,pl180"}; /* the PL18x primecell */
    TRY(OpenDevice(&g_dev, kCompat, 1));
    pl181 = (Pl181Mmio *)g_dev.regs;

    uint32_t pid0 = pl181->PERIPHID[0] & 0xFF;
    uint32_t pid1 = pl181->PERIPHID[1] & 0xFF;
    if (!((pid0 == 0x80 || pid0 == 0x81) && pid1 == 0x11)) {
        LOG_ERROR(LOG_TAG, "unexpected peripheral ID %02x %02x", pid0, pid1);
        return ERR_BADTYPE;
    }
    LOG_INFO(LOG_TAG, "detected PL18%u", pid0 == 0x80 ? 0 : 1);

    if (Pl181Setup() < 0)
        return ERR_IO;
    TRY(CreateSharedMemory(&g_buf, BUF_SIZE));
    TRY(InitLoop(loop));
    /* The card's capacity is not queried, so block_count stays unknown. */
    return StartBlockServer(
        server, loop, &(BlockSpec){.name = BLOCK_SD_CARD, .buf = g_buf, .transfer = Transfer});
}

int main(void)
{
    static Loop loop;
    static BlockServer server;
    Err rc = Start(&server, &loop);
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "cannot start: %s", StrToError(rc));
        return rc;
    }
    LOG_INFO(LOG_TAG, "serving " BLOCK_SD_CARD);
    return RunLoop(&loop);
}
