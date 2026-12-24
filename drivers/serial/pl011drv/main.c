/**
 * @file
 * @brief PL011 UART driver: provides the terminal "uart0".
 */

#include "pl011drv.h"
#include <driver/device.h>
#include <tty/client.h>
#include <util/udbg.h>

static Device g_dev;
static volatile Pl011Mmio *uart;
static TtyConn g_tty; /* closed until the UART is set up: input is thrown away before that */

static bool UartTxPump(void)
{
    if (!g_tty.shm)
        return false;
    TtyShm *shm = g_tty.shm;
    bool popped = false;
    while (!(uart->fr & FR_TXFF)) {
        uint8_t b = 0;
        if (PopShmRing(&shm->down_hdr, shm->down_data, &b, 1) == 0) {
            uart->imsc &= ~IMSC_TXIM;
            return popped;
        }
        uart->dr = b;
        popped = true;
    }
    uart->imsc |= IMSC_TXIM;
    return popped;
}

static bool UartRxPump(void)
{
    bool pushed_any = false;
    while (!(uart->fr & FR_RXFE)) {
        if (g_tty.shm && GetShmRingFree(&g_tty.shm->up_hdr) == 0) {
            uart->imsc &= ~(IMSC_RXIM | IMSC_RTIM);
            return pushed_any;
        }
        uint32_t dr = uart->dr;
        if (dr & 0xF00U) {
            uart->rsr = 0xFU;
            continue;
        }
        if (!g_tty.shm)
            continue;
        uint8_t b = (uint8_t)(dr & 0xFFU);
        PushShmRing(&g_tty.shm->up_hdr, g_tty.shm->up_data, &b, 1);
        pushed_any = true;
    }
    uart->imsc |= (IMSC_RXIM | IMSC_RTIM);
    return pushed_any;
}

/** @brief Moves bytes both ways until there is nothing left to do, then tells ttysvc. */
static void Pump(void)
{
    bool moved = false;
    do {
        uart->icr = ICR_ALL;
        moved |= UartRxPump();
        moved |= UartTxPump();
        /* Clearing the interrupt can hide a byte that came after the pump, so look again, unless
         * the byte is only there because ttysvc's ring is full. */
    } while (!(uart->fr & FR_RXFE) && GetShmRingFree(&g_tty.shm->up_hdr) > 0);
    if (moved)
        NotifyTty(&g_tty);
}

static void OnIrq(Device *dev, void *ctx)
{
    (void)dev;
    (void)ctx;
    Pump();
}

static void OnBell(void *ctx)
{
    (void)ctx;
    Pump();
}

static Err Start(Loop *loop)
{
    static const char *const kCompat[] = {"arm,pl011", "arm,pl011-axi"};
    TRY(OpenDevice(&g_dev, kCompat, 2));
    uart = (volatile Pl011Mmio *)g_dev.regs;
    uart->imsc = 0;
    uart->cr = 0;
    uart->icr = ICR_ALL;
    uart->ifls = (uart->ifls & ~IFLS_RX_MASK) | IFLS_RX_1_8;
    uart->lcrh = LCRH_FEN | LCRH_WLEN_8;
    uart->cr = CR_UARTEN | CR_TXE | CR_RXE;
    uart->icr = ICR_ALL;

    TRY(InitLoop(loop));
    TRY(OpenTty(&g_tty, &(TtySpec){.kind = TTY_KIND_PROVIDER,
                                   .name = "uart0",
                                   .timeout = TIMEOUT_INFINITE,
                                   .loop = loop,
                                   .on_bell = OnBell}));
    TRY(SetDeviceIrqHandler(&g_dev, loop, OnIrq, NULL));
    uart->imsc = (IMSC_RXIM | IMSC_RTIM);
    return ZUZU_OK;
}

int main(void)
{
    static Loop loop;
    Err rc = Start(&loop);
    UserspaceDebugLog("pl011drv: %s rc=%d", rc == ZUZU_OK ? "up" : "cannot start", (int)rc);
    if (rc != ZUZU_OK)
        return rc;
    return RunLoop(&loop);
}
