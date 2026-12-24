#include <msg/server.h>
#include <proto/net.h>
#include <util/log.h>

#include "api/session.h"
#include "api/socket.h"
#include "apps/dns.h"
#include "apps/echo.h"
#include "base/globals.h"
#include "base/netrand.h"
#include "base/timer.h"
#include "ctl/attach.h"
#include "ctl/netcfg.h"
#include "ctl/ops.h"
#include "ipv4/arp.h"
#include "ipv4/dhcp.h"
#include "ipv4/nat.h"
#include "ipv4/route.h"
#include "netif/eth.h"
#include "tcp/tcp.h"
#include "udp/port.h"
#include "udp/udp.h"

#define LEGACY_POLL_CAP 50u

static const char *g_service = NET_SERVICE;

/** @brief Notices driver link changes and restarts ARP and DHCP to match. */
static void CheckLink(void)
{
    for (int i = 0; i < NETIF_MAX; i++) {
        NetInterface *nif = &netifs[i];
        if (!NetifAttached(nif))
            continue;
        bool up = !nif->drv.stats->link_down;
        if (up == nif->link_up)
            continue;
        nif->link_up = up;
        if (!up) {
            LOG_INFO(LOG_TAG, "%s: link down", nif->name);
            ArpFlush(nif);
            DhcpLinkDown(nif);
        } else {
            LOG_INFO(LOG_TAG, "%s: link up", nif->name);
            DhcpLinkUp(nif);
        }
    }
}

/* Fires once the lease is first acquired: the network is now usable. */
static __attribute__((cold)) void OnDhcpBound(NetInterface *nif)
{
    LOG_INFO(LOG_TAG, "network up: %s ip %u.%u.%u.%u gw %u.%u.%u.%u dns %u.%u.%u.%u", nif->name,
             IP4(nif->ip), IP4(RouteGateway(nif)), IP4(nif->dns));
}

static const Op g_ops[] = {
    {NET_IF_GET, sizeof(NetIndexRequest), 0, OpIfGet},
    {NET_IF_SET_ADDR, sizeof(NetIfAddrRequest), 0, OpIfSetAddr},
    {NET_IF_SET_FLAGS, sizeof(NetIfFlagsRequest), 0, OpIfSetFlags},
    {NET_IF_SET_FILTER, sizeof(NetIfFilterRequest), 0, OpIfSetFilter},
    {NET_ROUTE_GET, sizeof(NetIndexRequest), 0, OpRouteGet},
    {NET_ROUTE_ADD, sizeof(NetRouteRequest), 0, OpRouteChange},
    {NET_ROUTE_DEL, sizeof(NetRouteRequest), 0, OpRouteChange},
    {NET_NAT_GET, sizeof(NetIndexRequest), 0, OpNatGet},
    {NET_NAT_STATS, sizeof(ProtoRequest), 0, OpNatStats},
    {SOCK_OPEN, sizeof(SockOpenRequest), OP_SESSION | OP_HANDLE, OpSockOpen},
    {SOCK_BIND, sizeof(SockBindRequest), OP_SESSION, OpSockBind},
    {SOCK_LISTEN, sizeof(SockListenRequest), OP_SESSION, OpSockListen},
    {SOCK_CONNECT, sizeof(SockConnectRequest), OP_SESSION, OpSockConnect},
    {SOCK_ACCEPT, sizeof(SockRequest), OP_SESSION | OP_HANDLE, OpSockAccept},
    {SOCK_SETOPT, sizeof(SockOptRequest), OP_SESSION, OpSockSetOpt},
    {SOCK_CLOSE, sizeof(SockRequest), OP_SESSION, OpSockClose},
};

/** @brief Milliseconds until a timer or a poller needs to run. */
static uint32_t SleepMs(void)
{
    if (PacketRingPeek(netif_lo.drv.rx_ring))
        return TIMEOUT_POLL;
    uint32_t next = TimerNextDeadline(LEGACY_POLL_CAP);
    if (next == TIMER_NO_DEADLINE)
        return LEGACY_POLL_CAP;
    int32_t left = (int32_t)(next - NetNowMs());
    return left <= 0 ? TIMEOUT_POLL : MIN((uint32_t)left, LEGACY_POLL_CAP);
}

/** @brief Handles up to a ring of frames that arrived on @p nif. */
static void DrainRx(NetInterface *nif)
{
    NicFrame *frame;
    for (int budget = NIC_RING_DEPTH;
         budget > 0 && (frame = PacketRingPeek(nif->drv.rx_ring)) != NULL; budget--) {
        uint32_t len = frame->len;
        if (nif == &netif_lo) {
            nif->drv.stats->stat[NIC_STAT_TX_PACKETS]++;
            nif->drv.stats->stat[NIC_STAT_RX_PACKETS]++;
        }
        if (len <= NIC_FRAME_SIZE)
            EthRx(nif, frame->data, (uint16_t)len);
        PacketRingConsume(nif->drv.rx_ring);
    }
}

int main(int argc, char **argv)
{
    Err retval = ZUZU_OK;

    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '/') {
            g_service = argv[i];
        } else if (!AttachParseStatic(argv[i])) {
            LOG_ERROR(LOG_TAG, "bad argument %s (want /svc/name or ifname=a.b.c.d/n)", argv[i]);
            return ERR_BADARG;
        }
    }

    retval = NetRandInit();
    if (retval < 0) {
        LOG_ERROR(LOG_TAG, "no random seed: %s", StrToError(retval));
        return retval;
    }

    NetCfgLoad(g_service);
    NetifInit();
    SocketInit();
    TimerInit();
    NatInit();

    ArpInit();
    UdpInit();
    PortInit();
    DnsInit();
    DhcpInit(OnDhcpBound); /* each attached netif starts its client; OnDhcpBound fires when bound */

    EchoInit();

    static Loop loop;
    static Server server;
    TRY(LoopInit(&loop));
    retval = AttachStart(&loop, g_service);
    if (retval == ZUZU_OK)
        retval = ServerStart(&server, &loop,
                             &(ServerSpec){.name = g_service,
                                           .ops = g_ops,
                                           .op_count = OP_COUNT(g_ops),
                                           .sessions = &session_class});
    if (retval != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "cannot serve %s: %s", g_service, StrToError(retval));
        return retval;
    }

    LOG_INFO(LOG_TAG, "online");

    while (1) {
        retval = LoopStep(&loop, SleepMs());
        if (retval != ZUZU_OK && retval != ERR_TIMEOUT)
            return retval;
        CheckLink();

        /* Inbound frames go first, so that no timer fires for an answer that is already here. */
        for (int i = 0; i < NETIF_MAX; i++)
            DrainRx(&netifs[i]);
        DrainRx(&netif_lo);
        SocketPump();
        TcpFlushAcks();
        TimerRunExpired();

        ArpTick();
        DhcpTick();
        DnsTick();
    }
}
