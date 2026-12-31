/**
 * @file
 * @brief VideoCore property mailbox driver.
 */

#include <cpu/barrier.h>
#include <driver/device.h>
#include <msg/server.h>
#include <proto/mbox.h>
#include <stdint.h>
#include <string.h>
#include <util/log.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "mboxdrv"

#define MBOX_REG_OFFSET 0x880u

#define MBOX0_READ 0x00u
#define MBOX0_STATUS 0x18u
#define MBOX1_WRITE 0x20u
#define MBOX1_STATUS 0x38u

#define MBOX_FULL 0x80000000u
#define MBOX_EMPTY 0x40000000u

#define MBOX_CH_PROPERTY 8u

#define MBOX_REQUEST 0x00000000u
#define MBOX_RESP_OK 0x80000000u
#define MBOX_TAG_RESP 0x80000000u

#define VC_BUS_ALIAS 0xC0000000u
#define VC_RAM_LIMIT 0x3C000000u

#define MBOX_SPIN_LIMIT 10000000u

static const char *const kCompat[] = {"brcm,bcm2835-mbox"};

static volatile uint8_t *g_regs;
static volatile uint32_t *g_buf;
static uint32_t g_buf_bus;
static Device g_dev;
static DmaBuf g_dma;

static inline uint32_t RegRead(uint32_t off) { return *(volatile uint32_t *)(g_regs + off); }

static inline void RegWrite(uint32_t off, uint32_t v) { *(volatile uint32_t *)(g_regs + off) = v; }

static Err MboxCall(void)
{
    uint32_t msg = g_buf_bus | MBOX_CH_PROPERTY;

    DsbSy();
    uint32_t spins = 0;
    while (RegRead(MBOX1_STATUS) & MBOX_FULL) {
        if (++spins > MBOX_SPIN_LIMIT)
            return ERR_TIMEOUT;
    }
    RegWrite(MBOX1_WRITE, msg);

    for (;;) {
        spins = 0;
        while (RegRead(MBOX0_STATUS) & MBOX_EMPTY) {
            if (++spins > MBOX_SPIN_LIMIT)
                return ERR_TIMEOUT;
        }
        uint32_t got = RegRead(MBOX0_READ);
        if (got == msg)
            break;
        LOG_WARN(LOG_TAG, "dropping stray reply 0x%08x", got);
    }
    DsbSy();
    g_buf[0] = 0;
    return ZUZU_OK;
}

#define MBOX_FINISH_MS 1000u

/** @brief Waits for the reply to a request that was cut off, so the buffer is free again. */
static void FinishLastCall(void)
{
    uint32_t msg = g_buf_bus | MBOX_CH_PROPERTY;
    for (uint32_t ms = 0; g_buf[0] != 0 && ms < MBOX_FINISH_MS; ms++) {
        while (!(RegRead(MBOX0_STATUS) & MBOX_EMPTY)) {
            if (RegRead(MBOX0_READ) == msg)
                g_buf[0] = 0;
        }
        if (g_buf[0] != 0)
            Sleep(1);
    }
    if (g_buf[0] != 0)
        LOG_WARN(LOG_TAG, "no reply to the last request");
    g_buf[0] = 0;
}

static Err RunTag(uint32_t tag, const uint8_t *in, uint32_t buf_len, uint32_t req_len,
                  uint8_t *out, uint32_t *resp_len)
{
    uint32_t value_words = (buf_len + 3u) / 4u;
    uint32_t total_words = 2u + 3u + value_words + 1u;

    FinishLastCall();
    g_buf[1] = MBOX_REQUEST;
    g_buf[2] = tag;
    g_buf[3] = value_words * 4u;
    g_buf[4] = req_len;
    for (uint32_t i = 0; i < value_words; i++) {
        uint32_t w = 0;
        for (uint32_t b = 0; b < 4u; b++) {
            uint32_t idx = i * 4u + b;
            if (idx < req_len)
                w |= (uint32_t)in[idx] << (8u * b);
        }
        g_buf[5u + i] = w;
    }
    g_buf[5u + value_words] = 0;

    g_buf[0] = total_words * 4u;
    Err rc = MboxCall();
    if (rc != ZUZU_OK)
        return rc;

    if (g_buf[1] != MBOX_RESP_OK || !(g_buf[4] & MBOX_TAG_RESP)) {
        LOG_WARN(LOG_TAG, "tag 0x%08x refused: code 0x%08x tag 0x%08x", tag, g_buf[1], g_buf[4]);
        return ERR_IO;
    }

    uint32_t len = g_buf[4] & ~MBOX_TAG_RESP;
    uint32_t n = len < buf_len ? len : buf_len;
    for (uint32_t i = 0; i < n; i++)
        out[i] = (uint8_t)(g_buf[5u + i / 4u] >> (8u * (i % 4u)));
    *resp_len = len;
    return ZUZU_OK;
}

static Err OnProperty(Request *r, const void *msg)
{
    const MboxRequest *req = msg;
    if (req->buf_len > MBOX_VALUE_MAX || req->req_len > req->buf_len ||
        r->len < offsetof(MboxRequest, value) + req->req_len)
        return ERR_BADARG;

    MboxReply rep = {0};
    TRY(RunTag(req->tag, req->value, req->buf_len, req->req_len, rep.value, &rep.resp_len));
    uint32_t n = rep.resp_len < req->buf_len ? rep.resp_len : req->buf_len;
    return ReplyMessage(r, &rep, (uint32_t)offsetof(MboxReply, value) + n);
}

static const Op kOps[] = {
    {MBOX_PROPERTY, offsetof(MboxRequest, value), 0, OnProperty},
};

static Err MboxInit(void)
{
    TRY(OpenDevice(&g_dev, kCompat, 1));
    g_regs = (volatile uint8_t *)g_dev.regs + MBOX_REG_OFFSET;

    if (AdoptDmaBuffer(&g_dma, &g_dev, 4096, DMA_BIDIRECTIONAL) != ZUZU_OK)
        TRY(CreateDmaBuffer(&g_dma, &g_dev, 4096, DMA_BIDIRECTIONAL, false));
    if (g_dma.bus >= VC_RAM_LIMIT) {
        LOG_ERROR(LOG_TAG, "buffer at 0x%lx is out of VideoCore reach", (unsigned long)g_dma.bus);
        return ERR_NOMEM;
    }
    g_buf = g_dma.shm.ptr;
    g_buf_bus = (uint32_t)g_dma.bus | VC_BUS_ALIAS;

    uint8_t mac[8];
    uint32_t len = 0;
    Err rc = RunTag(MBOX_TAG_GET_MAC, NULL, sizeof(mac), 0, mac, &len);
    if (rc == ZUZU_OK)
        LOG_INFO(LOG_TAG, "board MAC %02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2],
                 mac[3], mac[4], mac[5]);
    else
        LOG_WARN(LOG_TAG, "MAC query failed: %s", StrToError(rc));
    return ZUZU_OK;
}

int main(void)
{
    static Loop loop;
    static Server server;
    Err rc = MboxInit();
    if (rc == ZUZU_OK)
        rc = InitLoop(&loop);
    if (rc == ZUZU_OK)
        rc = StartServer(
            &server, &loop,
            &(ServerSpec){.name = MBOX_SERVICE, .ops = kOps, .op_count = OP_COUNT(kOps)});
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "cannot start: %s", StrToError(rc));
        return rc;
    }
    return RunLoop(&loop);
}
