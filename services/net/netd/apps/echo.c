#include "apps/echo.h"
#include "base/globals.h"
#include "udp/udp.h"
#include <util/log.h>

/** @brief Sends every datagram on port 7 back to its sender. */
static void UdpEchoHandler(NetInterface *in, Ipv4Addr src_ip, NetPort src_port, NetPort dst_port,
                           const uint8_t *data, uint16_t len)
{
    (void)in;
    LOG_DEBUG(LOG_TAG, "UDP echo from %u.%u.%u.%u:%d to port %d", IP4(src_ip), src_port, dst_port);
    UdpSend(src_ip, dst_port, src_port, data, len);
}

void EchoInit(void) { UdpBind(7, UdpEchoHandler); }
