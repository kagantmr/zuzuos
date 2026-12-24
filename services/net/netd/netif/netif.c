#include "netif/netif.h"
#include "ipv4/route.h"

NetInterface netifs[NETIF_MAX];

/** @brief What an interface without a driver reports. */
static NicStats no_driver = {.link_down = 1};

static NicRing lo_ring;
static NicStats lo_stats;

NetInterface netif_lo = {
    .name = "lo",
    .index = NETIF_MAX,
    .link_up = true,
    .flags = NET_IF_F_LOOPBACK,
    .drv = {.tx_ring = &lo_ring, .rx_ring = &lo_ring, .stats = &lo_stats},
};

void NetifInit(void)
{
    for (uint8_t i = 0; i < NETIF_MAX; i++) {
        netifs[i].index = i;
        netifs[i].drv.stats = &no_driver;
    }
    netif_lo.ip = htonl(LOCALHOST_IP);
    netif_lo.netmask = htonl(LOCALHOST_MASK);
    RouteAdd(htonl(LOCALHOST_IP), 8, 0, &netif_lo, 0, ROUTE_LOOPBACK);
}

void NetifSetDriver(NetInterface *n, Session *s)
{
    NicShm *shm = s->shm.ptr;
    n->known = true;
    n->drv =
        (NetifDriver){.session = s, .tx_ring = &shm->tx, .rx_ring = &shm->rx, .stats = &shm->stats};
}

void NetifDropDriver(NetInterface *n) { n->drv = (NetifDriver){.stats = &no_driver}; }

void NetifSendFilter(NetInterface *n)
{
    if (!n->drv.session)
        return;
    NicShm *shm = n->drv.session->shm.ptr;
    shm->filter = n->filter;
    __atomic_fetch_add(&shm->filter_seq, 1, __ATOMIC_RELEASE);
    NotifySession(n->drv.session);
}

NetInterface *NetifDefault(void)
{
    const Route *r = RouteDefault(NULL);
    if (r)
        return r->nif;
    for (int i = 0; i < NETIF_MAX; i++)
        if (NetifAttached(&netifs[i]))
            return &netifs[i];
    return &netifs[0];
}

NetInterface *NetifRoute(Ipv4Addr dst)
{
    if (Ipv4IsLoopback(dst) || NetifByIp(dst))
        return &netif_lo;
    const Route *r = RouteLookup(dst);
    return r ? r->nif : NetifDefault();
}

NetInterface *NetifByIp(Ipv4Addr ip)
{
    if (ip == 0)
        return NULL;
    for (int i = 0; i < NETIF_MAX; i++)
        if (NetifAttached(&netifs[i]) && netifs[i].ip == ip)
            return &netifs[i];
    return NULL;
}
