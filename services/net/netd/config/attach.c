#include "config/attach.h"
#include "core/globals.h"
#include "ipv4/arp.h"
#include "ipv4/dhcp.h"
#include "ipv4/route.h"
#include "netif/netif.h"
#include <net/protocols/nic.h>
#include <string.h>
#include <util/log.h>
#include <zuzu/zuzu.h>

/** @brief An address given on the command line as ifname=a.b.c.d/n. */
typedef struct {
    char name[NETIF_NAME_MAX]; /**< Interface it applies to. */
    Ipv4Addr ip;               /**< Address. */
    Ipv4Addr netmask;          /**< Mask built from the prefix length. */
} StaticAddr;

static StaticAddr g_static[NETIF_MAX];
static int g_static_count;

/** @brief Parse "ifname=a.b.c.d/n" into the next g_static entry; false if malformed. */
bool AttachParseStatic(const char *arg)
{
    const char *eq = strchr(arg, '=');
    if (!eq || eq == arg || (size_t)(eq - arg) >= NETIF_NAME_MAX || g_static_count >= NETIF_MAX)
        return false;

    StaticAddr *s = &g_static[g_static_count];
    memset(s, 0, sizeof(*s));
    uint32_t prefix;
    if (!Ipv4ParseCidr(eq + 1, &s->ip, &prefix))
        return false;
    memcpy(s->name, arg, (size_t)(eq - arg));
    s->netmask = Ipv4PrefixMask(prefix);
    g_static_count++;
    return true;
}

/** @brief The command-line address for interface @p name, or NULL. */
static const StaticAddr *StaticAddrFor(const char *name)
{
    for (int i = 0; i < g_static_count; i++)
        if (!strncmp(g_static[i].name, name, NETIF_NAME_MAX))
            return &g_static[i];
    return NULL;
}

/** @brief tcpip side of a driver handshake: installs the rings the ctl thread mapped. */
__attribute__((cold)) void AttachApply(const CtlAttach *a)
{
    NetInterface *nif = &netifs[a->slot];
    NetifDriver old = nif->drv;

    memcpy(nif->mac, a->mac, sizeof(nif->mac));
    memcpy(nif->name, a->name, sizeof(nif->name));
    nif->drv.tx_ring = a->tx_ring;
    nif->drv.rx_ring = a->rx_ring;
    nif->drv.stats = (NicStatsBlock *)((uint8_t *)a->rx_ring + NIC_STATS_OFFSET);
    nif->drv.cntl = (NicCntlBlock *)((uint8_t *)a->rx_ring + NIC_CNTL_OFFSET);
    nif->drv.doorbell = a->doorbell;
    nif->link_up = !nif->drv.stats->link_down;

    if (!a->reattach) {
        const StaticAddr *s = StaticAddrFor(nif->name);
        if (!s) {
            DhcpStart(nif);
            return;
        }
        nif->ip = s->ip;
        nif->netmask = s->netmask;
        RouteSetConnected(nif);
        LOG_INFO(LOG_TAG, "%s: static %u.%u.%u.%u mask %u.%u.%u.%u", nif->name, IP4(nif->ip),
                 IP4(nif->netmask));
        return;
    }

    if (old.cntl) {
        for (uint32_t i = 0; i < NIC_MCAST_MAX; i++)
            for (uint32_t b = 0; b < MAC_ADDR_LEN; b++)
                nif->drv.cntl->mcast[i][b] = old.cntl->mcast[i][b];
        nif->drv.cntl->mcast_count = old.cntl->mcast_count;
        nif->drv.cntl->flags = old.cntl->flags;
        Signal(nif->drv.doorbell, NIC_DOORBELL_CNTL, false);
    }
    if (old.tx_ring)
        MemUnmap(old.tx_ring);
    if (old.rx_ring)
        MemUnmap(old.rx_ring);
    if (old.doorbell >= 0)
        HandleClose(old.doorbell);

    ArpFlush(nif);
    DhcpLinkUp(nif);
}
