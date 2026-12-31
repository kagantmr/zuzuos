/**
 * @file
 * @brief PL050 driver: PS/2 keyboard and mouse.
 */

#include "kmi.h"
#include "ps2dec.h"
#include <dev/hid.h>
#include <driver/device.h>
#include <gfx/input.h>
#include <util/log.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "pl050drv"

typedef enum { KMI_ROLE_NONE = 0, KMI_ROLE_KBD = 1, KMI_ROLE_MOUSE = 2 } KmiRole;

typedef struct {
    Device dev;
    volatile Pl050Mmio *kmi;
    Ps2Decoder dec;
    KmiRole role;
    uint8_t index;
    uint8_t pkt[3];
    uint8_t pkt_len;
    uint8_t buttons;
} KmiPort;

#define MOUSE_SYNC 0x08u
#define MOUSE_X_SIGN 0x10u
#define MOUSE_Y_SIGN 0x20u
#define MOUSE_OVERFLOW 0xC0u
#define MOUSE_BUTTONS 0x07u

static InputSender g_sender;
static KmiPort g_ports[2];

#define KMI_TX_TIMEOUT_MS 20

static Err KmiTx(KmiPort *p, uint8_t byte)
{
    uint64_t start = GetUptimeMs();
    while (!(p->kmi->stat & KMISTAT_TXEMPTY)) {
        if (GetUptimeMs() - start > KMI_TX_TIMEOUT_MS)
            return ERR_TIMEOUT;
    }
    p->kmi->data = byte;
    return ZUZU_OK;
}

static int KmiRx(KmiPort *p, Duration to_ms)
{
    uint64_t start = GetUptimeMs();
    for (;;) {
        uint32_t stat = p->kmi->stat;
        if (stat & KMISTAT_RXFULL) {
            uint8_t byte = (uint8_t)p->kmi->data;
            return byte;
        }
        if (GetUptimeMs() - start >= to_ms)
            return ERR_TIMEOUT;
        Sleep(1);
    }
}

static int KmiFlush(KmiPort *p)
{
    while (p->kmi->stat & KMISTAT_RXFULL) {
        uint32_t data = p->kmi->data;
        (void)data;
    }
    return 0;
}

#define KMI_ACK 0xFA
#define KMI_RESEND 0xFE
#define KMI_CMD_RETRIES 3
#define KMI_ACK_TIMEOUT_MS 50

static Err KmiSendAck(KmiPort *p, uint8_t cmd)
{
    KmiFlush(p);
    for (int attempt = 0; attempt < KMI_CMD_RETRIES; attempt++) {
        Err rc = KmiTx(p, cmd);
        if (rc != ZUZU_OK)
            return rc;

        int reply = KmiRx(p, KMI_ACK_TIMEOUT_MS);
        if (reply == KMI_ACK)
            return ZUZU_OK;
        if (reply == ERR_TIMEOUT)
            return ERR_TIMEOUT;
        if (reply != KMI_RESEND && reply != ERR_IO)
            return ERR_MALFORMED;
    }
    return ERR_IO;
}

static Err PortOpen(KmiPort *p, uint32_t nth)
{
    static const char *const kCompat[] = {"arm,pl050"};
    TRY(OpenNthDevice(&p->dev, kCompat, 1, nth));
    p->kmi = (volatile Pl050Mmio *)p->dev.regs;
    p->index = (uint8_t)nth;
    return ZUZU_OK;
}

static const char *RoleName(KmiRole role)
{
    switch (role) {
    case KMI_ROLE_KBD:
        return "keyboard";
    case KMI_ROLE_MOUSE:
        return "mouse";
    case KMI_ROLE_NONE:
        break;
    }
    return "none";
}

static Err PortProbe(KmiPort *p)
{
    unsigned n = (unsigned)p->index;
    p->role = KMI_ROLE_NONE;

    p->kmi->cr = 0;
    p->kmi->clk = 100;
    p->kmi->cr = KMICR_EN;
    KmiFlush(p);

    Err rc = KmiSendAck(p, 0xFF);
    if (rc == ERR_TIMEOUT) {
        LOG_INFO(LOG_TAG, "port %u: no device", n);
        return ZUZU_OK;
    }
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "port %u: reset failed: %s", n, StrToError(rc));
        return rc;
    }

    int bat = KmiRx(p, 1000);
    if (bat != 0xAA) {
        LOG_ERROR(LOG_TAG, "port %u: self-test failed (reply %d)", n, bat);
        return ERR_IO;
    }
    int extra = KmiRx(p, 100);
    LOG_DEBUG(LOG_TAG, "port %u: after self-test %d", n, extra);

    rc = KmiSendAck(p, 0xF5);
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "port %u: disable scanning failed: %s", n, StrToError(rc));
        return rc;
    }
    rc = KmiSendAck(p, 0xF2);
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "port %u: identify failed: %s", n, StrToError(rc));
        return rc;
    }

    int id0 = KmiRx(p, 50);
    if (id0 == 0xAB) {
        int id1 = KmiRx(p, 50);
        if (id1 != 0x83 && id1 != 0xC1)
            LOG_WARN(LOG_TAG, "port %u: unexpected keyboard id byte %d", n, id1);
        else
            LOG_INFO(LOG_TAG, "port %u: keyboard, id ab %02x", n, id1);
        p->role = KMI_ROLE_KBD;
    } else if (id0 == 0x00 || id0 == 0x03 || id0 == 0x04) {
        LOG_INFO(LOG_TAG, "port %u: mouse, id %02x", n, id0);
        p->role = KMI_ROLE_MOUSE;
    } else {
        LOG_INFO(LOG_TAG, "port %u: keyboard, no id (reply %d)", n, id0);
        p->role = KMI_ROLE_KBD;
    }

    if (p->role == KMI_ROLE_MOUSE) {
        rc = KmiSendAck(p, 0xF4);
        if (rc != ZUZU_OK) {
            LOG_ERROR(LOG_TAG, "port %u: enable reporting failed: %s", n, StrToError(rc));
            p->role = KMI_ROLE_NONE;
            return rc;
        }
        p->pkt_len = 0;
        p->buttons = 0;
    }

    if (p->role == KMI_ROLE_KBD) {
        rc = KmiSendAck(p, 0xF4);
        if (rc != ZUZU_OK) {
            LOG_ERROR(LOG_TAG, "port %u: enable scanning failed: %s", n, StrToError(rc));
            p->role = KMI_ROLE_NONE;
            return rc;
        }
        Ps2DecoderInit(&p->dec);
    }
    return ZUZU_OK;
}

static void MouseFeed(KmiPort *p, uint8_t byte)
{
    if (p->pkt_len == 0 && !(byte & MOUSE_SYNC))
        return;
    p->pkt[p->pkt_len++] = byte;
    if (p->pkt_len < sizeof(p->pkt))
        return;
    p->pkt_len = 0;

    uint8_t b0 = p->pkt[0];
    if (b0 & MOUSE_OVERFLOW)
        return;
    int32_t dx = (int32_t)p->pkt[1] - ((b0 & MOUSE_X_SIGN) ? 256 : 0);
    int32_t dy = (int32_t)p->pkt[2] - ((b0 & MOUSE_Y_SIGN) ? 256 : 0);

    uint8_t buttons = b0 & MOUSE_BUTTONS;
    uint8_t changed = buttons ^ p->buttons;
    p->buttons = buttons;

    if (dx)
        SendInput(&g_sender, INPUT_EV_REL, INPUT_REL_X, dx);
    if (dy)
        SendInput(&g_sender, INPUT_EV_REL, INPUT_REL_Y, -dy);
    if (changed & 0x01u)
        SendInput(&g_sender, INPUT_EV_BTN, INPUT_BTN_LEFT, (buttons & 0x01u) != 0);
    if (changed & 0x02u)
        SendInput(&g_sender, INPUT_EV_BTN, INPUT_BTN_RIGHT, (buttons & 0x02u) != 0);
    if (changed & 0x04u)
        SendInput(&g_sender, INPUT_EV_BTN, INPUT_BTN_MIDDLE, (buttons & 0x04u) != 0);
    if (dx || dy || changed)
        SendInput(&g_sender, INPUT_EV_SYN, 0, 0);
}

static void PortDrain(KmiPort *p)
{
    while (p->kmi->stat & KMISTAT_RXFULL) {
        uint8_t byte = (uint8_t)p->kmi->data;
        if (p->role == KMI_ROLE_MOUSE) {
            MouseFeed(p, byte);
            continue;
        }
        if (p->role != KMI_ROLE_KBD)
            continue;

        Ps2KeyEvent ev;
        if (!Ps2DecoderFeed(&p->dec, byte, &ev))
            continue;
        SendInput(&g_sender, INPUT_EV_KEY, ev.usage, ev.pressed ? 1 : 0);
        SendInput(&g_sender, INPUT_EV_SYN, 0, 0);
    }
    FlushInput(&g_sender);
}

static void OnIrq(Device *dev, void *ctx)
{
    (void)dev;
    PortDrain(ctx);
}

/** @brief Releases the modifiers and buttons that the last run may have left held. */
static void ReleaseHeld(void)
{
    static const uint16_t kButtons[] = {INPUT_BTN_LEFT, INPUT_BTN_RIGHT, INPUT_BTN_MIDDLE};
    for (uint16_t key = HID_KEY_LCTRL; key <= HID_KEY_RGUI; key++)
        SendInput(&g_sender, INPUT_EV_KEY, key, 0);
    for (uint32_t i = 0; i < sizeof(kButtons) / sizeof(kButtons[0]); i++)
        SendInput(&g_sender, INPUT_EV_BTN, kButtons[i], 0);
    SendInput(&g_sender, INPUT_EV_SYN, 0, 0);
    FlushInput(&g_sender);
}

static Err Start(Loop *loop)
{
    TRY(InitLoop(loop));
    for (uint32_t i = 0; i < 2; i++)
        TRY(PortOpen(&g_ports[i], i));
    for (uint32_t i = 0; i < 2; i++) {
        Err rc = PortProbe(&g_ports[i]);
        if (rc != ZUZU_OK)
            LOG_ERROR(LOG_TAG, "port %u unusable: %s", (unsigned)i, StrToError(rc));
    }
    LOG_INFO(LOG_TAG, "port 0: %s, port 1: %s", RoleName(g_ports[0].role),
             RoleName(g_ports[1].role));

    ReleaseHeld();

    bool any = false;
    for (uint32_t i = 0; i < 2; i++) {
        KmiPort *p = &g_ports[i];
        if (p->role == KMI_ROLE_NONE)
            continue;
        TRY(SetDeviceIrqHandler(&p->dev, loop, OnIrq, p));
        p->kmi->cr = KMICR_EN | KMICR_RXINTREN;
        any = true;
    }
    return any ? ZUZU_OK : ERR_NOENT;
}

int main(void)
{
    static Loop loop;
    Err rc = Start(&loop);
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "cannot start: %s", StrToError(rc));
        return rc;
    }
    return RunLoop(&loop);
}
