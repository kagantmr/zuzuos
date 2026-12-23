#include <dev/devm.h>
#include <net/protocols/netd.h>
#include <net/protocols/nic.h>
#include <zuzu/types.h>
#include <util/log.h>
#include <zuzu/service.h>
#include <zuzu/zuzu.h>

#include "api/session.h"
#include "api/socket.h"
#include "apps/dns.h"
#include "apps/echo.h"
#include "ctl/attach.h"
#include "ctl/ctl.h"
#include "ctl/netcfg.h"
#include "ctl/ops.h"
#include "base/globals.h"
#include "base/netrand.h"
#include "base/timer.h"
#include "ipv4/arp.h"
#include "ipv4/dhcp.h"
#include "ipv4/nat.h"
#include "ipv4/route.h"
#include "netif/eth.h"
#include "tcp/tcp.h"
#include "udp/port.h"
#include "udp/udp.h"

Handle g_svc_port = -1;
Handle g_event = -1;

#define LEGACY_POLL_CAP 50u

static const char *g_service = NETD_DEFAULT_SERVICE;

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
    LOG_INFO(LOG_TAG, "network up: %s ip %u.%u.%u.%u gw %u.%u.%u.%u dns %u.%u.%u.%u",
             nif->name, IP4(nif->ip), IP4(RouteGateway(nif)), IP4(nif->dns));
}

/** @brief Creates the service port and event and registers g_service. */
static Err InitNetdServices(void)
{
    Err retval = ZUZU_OK;

    g_svc_port = CreatePort();
    if (g_svc_port < 0) {
        return g_svc_port;
    }

    g_event = CreateEvent();
    if (g_event < 0)
        return g_event;

    retval = RegisterService(g_service, g_svc_port);
    if (retval < 0) {
        LOG_ERROR(LOG_TAG, "registration failed");
        return retval;
    }

    return retval;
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

    retval = InitNetdServices();
    if (retval < 0)
        return retval;

    TimerInit();
    NatInit();

    retval = SessionInit(g_event);
    if (retval < 0)
        return retval;

    ArpInit();
    UdpInit();
    PortInit();
    DnsInit();
    DhcpInit(OnDhcpBound); /* each attached netif starts its client; OnDhcpBound fires when bound */

    EchoInit();

    retval = CtlStart();
    if (retval < 0)
        return retval;

    LOG_INFO(LOG_TAG, "online");

    while (1) {
        /* 1. size the sleep: until the next timer, but never longer than the
            cap, so the legacy pollers still get serviced. */
        uint32_t now = NetNowMs();
        uint32_t next = TimerNextDeadline(LEGACY_POLL_CAP);
        uint32_t sleep_ms;
        if (next == TIMER_NO_DEADLINE)
            sleep_ms = LEGACY_POLL_CAP;
        else if ((int32_t)(next - now) <= 0)
            sleep_ms = TIMEOUT_POLL; /* already overdue: don't block */
        else
            sleep_ms = next - now > LEGACY_POLL_CAP ? LEGACY_POLL_CAP : next - now;
        if (PacketRingPeek(netif_lo.drv.rx_ring))
            sleep_ms = TIMEOUT_POLL;

        /* 2. one wait for the driver, the ctl mailbox and every session */
        EventWaitResult ev = WaitOnEvent(g_event, sleep_ms, 0, false);
        CheckLink();

        /* 3. DRAIN RX FIRST: process inbound before any timer fires */
        NicFrame *frame;
        for (int i = 0; i < NETIF_MAX; i++) {
            while ((frame = PacketRingPeek(netifs[i].drv.rx_ring)) != NULL) {
                EthRx(&netifs[i], frame->data, (uint16_t)frame->len);
                PacketRingConsume(netifs[i].drv.rx_ring);
            }
        }
        for (int budget = NIC_RING_DEPTH;
             budget > 0 && (frame = PacketRingPeek(netif_lo.drv.rx_ring)) != NULL; budget--) {
            netif_lo.drv.stats->stat[NIC_STAT_TX_PACKETS]++;
            netif_lo.drv.stats->stat[NIC_STAT_RX_PACKETS]++;
            EthRx(&netif_lo, frame->data, (uint16_t)frame->len);
            PacketRingConsume(netif_lo.drv.rx_ring);
        }

        PortWaitResult call;
        while (CtlNextCall(&call)) {
            if (call.xlen == sizeof(CtlAttach) &&
                *(const uint8_t *)GetMessageBox() == CTL_OP_ATTACH) {
                CtlAttach a;
                memcpy(&a, GetMessageBox(), sizeof(a));
                AttachApply(&a);
                continue;
            }
            if (!SessionHandle(&call))
                OpsHandleCall(&call);
        }
        if (ev.status == ZUZU_OK)
            SessionDoorbell(ev.bits);

        SocketPump();
        TcpFlushAcks();

        /* 4. THEN fire expired timers */
        TimerRunExpired();
        SessionReapDead();

        /* 5. legacy pollers, still bounded by the cap above */
        ArpTick();
        DhcpTick();
        DnsTick();
    }

    return 0;
}
