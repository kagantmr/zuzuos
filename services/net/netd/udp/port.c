#include "udp/port.h"
#include "base/globals.h"
#include "base/netrand.h"
#include <stdint.h>

/* Sized to the demux table: every held port ends up bound there too. */
#define PORT_MAX_HELD 64

static NetPort held[PORT_MAX_HELD];

__attribute__((cold)) void PortInit(void)
{
    for (int i = 0; i < PORT_MAX_HELD; i++)
        held[i] = 0;
}

static bool IsHeld(NetPort port)
{
    for (int i = 0; i < PORT_MAX_HELD; i++)
        if (held[i] == port)
            return true;
    return false;
}

/* Record ownership of an unheld port; false when the table is full. */
static bool hold(NetPort port)
{
    for (int i = 0; i < PORT_MAX_HELD; i++) {
        if (held[i] == 0) {
            held[i] = port;
            return true;
        }
    }
    return false;
}

__attribute__((cold)) bool PortReserve(NetPort port)
{
    if (port == 0 || IsHeld(port))
        return false;
    return hold(port);
}

__attribute__((cold)) NetPort PortAlloc(void)
{
    uint32_t span = PORT_EPHEMERAL_MAX - PORT_EPHEMERAL_MIN + 1;
    uint32_t start = NetRandU32() % span;
    for (uint32_t i = 0; i < span; i++) {
        NetPort port = (NetPort)(PORT_EPHEMERAL_MIN + (start + i) % span);
        if (!IsHeld(port))
            return hold(port) ? port : 0;
    }
    return 0; /* every ephemeral port is held */
}

__attribute__((cold)) void PortRelease(NetPort port)
{
    for (int i = 0; i < PORT_MAX_HELD; i++) {
        if (held[i] == port) {
            held[i] = 0;
            return;
        }
    }
}
