#include "ctl/ops.h"
#include "base/globals.h"
#include "ipv4/arp.h"
#include "ipv4/dhcp.h"
#include "ipv4/nat.h"
#include "ipv4/route.h"
#include "netif/netif.h"
#include <proto/net.h>
#include <proto/nic.h>
#include <string.h>
#include <util/log.h>

/** @brief First attached interface at slot @p start or later, then lo, or NULL. */
static NetInterface *NetifFrom(unsigned start)
{
    for (unsigned i = start; i < NETIF_MAX; i++)
        if (NetifAttached(&netifs[i]))
            return &netifs[i];
    return start <= NETIF_MAX ? &netif_lo : NULL;
}

/** @brief Bumped on every address or flag change; NET_IF_GET reports it. */
static uint32_t g_config_gen;

/** @brief Whether the caller may change the configuration; every caller is root for now. */
static bool NetdMayConfigure(const Request *r)
{
    (void)r;
    return true;
}

/** @brief The configurable interface in slot @p index, or NULL. */
static NetInterface *NetifAt(unsigned index)
{
    return index < NETIF_MAX && NetifAttached(&netifs[index]) ? &netifs[index] : NULL;
}

/** @brief Apply a NET_IF_SET_ADDR request to @p nif. */
static Err SetAddr(NetInterface *nif, const NetIfAddrRequest *req)
{
    if (nif->flags & NET_IF_F_DHCP)
        return ERR_BUSY;
    if (req->prefix_len > 32)
        return ERR_BADARG;

    ArpFlush(nif);
    nif->ip = req->ip;
    nif->netmask = req->ip ? GetIpv4PrefixMask(req->prefix_len) : 0;
    RouteSetConnected(nif);
    RouteFlush(nif, ROUTE_STATIC);
    if (nif->ip && req->gateway) {
        RouteAdd(0, 0, req->gateway, nif, 0, ROUTE_STATIC);
    }
    g_config_gen++;
    if (nif->ip) {
        ArpRequest(nif, nif->ip);
        LOG_INFO(LOG_TAG, "%s: address %u.%u.%u.%u/%u", nif->name, IP4(nif->ip),
                 (unsigned)req->prefix_len);
    } else {
        LOG_INFO(LOG_TAG, "%s: address cleared", nif->name);
    }
    return ZUZU_OK;
}

/** @brief Apply a NET_IF_SET_FLAGS request to @p nif. */
static Err SetFlags(NetInterface *nif, const NetIfFlagsRequest *req)
{
    if ((req->set | req->clear) & ~(uint32_t)NET_IF_F_SETTABLE)
        return ERR_BADARG;
    uint32_t flags = (nif->flags | req->set) & ~req->clear;
    uint32_t changed = flags ^ nif->flags;

    if (changed & NET_IF_F_DHCP) {
        if (flags & NET_IF_F_DHCP) {
            ArpFlush(nif);
            DhcpStart(nif);
        } else {
            DhcpStop(nif);
        }
    }
    nif->flags = (nif->flags & ~(uint32_t)NET_IF_F_FORWARD) | (flags & NET_IF_F_FORWARD);
    nif->flags = (nif->flags & ~(uint32_t)NET_IF_F_NAT) | (flags & NET_IF_F_NAT);
    if (changed) {
        g_config_gen++;
        LOG_INFO(LOG_TAG, "%s: flags 0x%x", nif->name, nif->flags);
    }
    return ZUZU_OK;
}

/** @brief Apply a NET_ROUTE_ADD or NET_ROUTE_DEL request. */
static Err SetRoute(uint32_t op, const NetRoute *req)
{
    if (req->prefix_len > 32)
        return ERR_BADARG;
    if (op == NET_ROUTE_DEL) {
        if (!RouteDel(req->dst, (uint8_t)req->prefix_len, ROUTE_STATIC))
            return ERR_NOENT;
    } else {
        NetInterface *nif = NetifAt(req->ifindex);
        if (!nif)
            return ERR_NOENT;
        if (req->gateway && (!nif->ip || !NetifOnLink(nif, req->gateway)))
            return ERR_BADARG;
        if (req->metric > UINT16_MAX)
            return ERR_BADARG;
        if (!RouteAdd(req->dst, (uint8_t)req->prefix_len, req->gateway, nif, (uint16_t)req->metric,
                      ROUTE_STATIC))
            return ERR_BUFFULL;
    }
    g_config_gen++;
    LOG_INFO(LOG_TAG, "route %s %u.%u.%u.%u/%u", op == NET_ROUTE_DEL ? "del" : "add", IP4(req->dst),
             (unsigned)req->prefix_len);
    return ZUZU_OK;
}

Err OpIfGet(Request *r, const void *msg)
{
    const NetIndexRequest *req = msg;
    const NetInterface *nif = NetifFrom(req->index);
    if (!nif)
        return ERR_NOENT;

    NetIfReply rep = {.status = ZUZU_OK,
                      .nif = {.index = nif->index,
                              .ip = nif->ip,
                              .netmask = nif->netmask,
                              .gateway = RouteGateway(nif),
                              .dns = nif->dns,
                              .link_up = !nif->drv.stats->link_down,
                              .filter = nif->filter,
                              .flags = nif->flags,
                              .config_gen = g_config_gen}};
    memcpy(rep.nif.mac, nif->mac, sizeof(rep.nif.mac));
    strncpy(rep.nif.name, nif->name, sizeof(rep.nif.name) - 1);
    for (int i = 0; i < NIC_STAT_COUNT; i++)
        rep.nif.stat[i] = nif->drv.stats->stat[i];
    return ReplyMessage(r, &rep, sizeof(rep));
}

Err OpIfSetAddr(Request *r, const void *msg)
{
    const NetIfAddrRequest *req = msg;
    if (!NetdMayConfigure(r))
        return ERR_NOPERM;
    NetInterface *nif = NetifAt(req->index);
    return nif ? SetAddr(nif, req) : ERR_NOENT;
}

Err OpIfSetFlags(Request *r, const void *msg)
{
    const NetIfFlagsRequest *req = msg;
    if (!NetdMayConfigure(r))
        return ERR_NOPERM;
    NetInterface *nif = NetifAt(req->index);
    return nif ? SetFlags(nif, req) : ERR_NOENT;
}

Err OpIfSetFilter(Request *r, const void *msg)
{
    const NetIfFilterRequest *req = msg;
    if (!NetdMayConfigure(r))
        return ERR_NOPERM;
    NetInterface *nif = NetifAt(req->index);
    if (!nif)
        return ERR_NOENT;
    if (req->filter.mcast_count > NIC_MCAST_MAX)
        return ERR_BADARG;
    nif->filter = req->filter;
    nif->filter.flags &= NIC_FILTER_PROMISC | NIC_FILTER_ALLMULTI;
    NetifSendFilter(nif);
    return ZUZU_OK;
}

Err OpRouteGet(Request *r, const void *msg)
{
    const NetIndexRequest *req = msg;
    const Route *route = RouteAt(req->index);
    if (!route)
        return ERR_NOENT;
    NetRouteReply rep = {.status = ZUZU_OK,
                         .route = {.dst = route->dst,
                                   .prefix_len = route->prefix_len,
                                   .gateway = route->gateway,
                                   .ifindex = route->nif->index,
                                   .metric = route->metric,
                                   .origin = route->origin}};
    return ReplyMessage(r, &rep, sizeof(rep));
}

Err OpRouteChange(Request *r, const void *msg)
{
    const NetRouteRequest *req = msg;
    return NetdMayConfigure(r) ? SetRoute(r->op, &req->route) : ERR_NOPERM;
}

Err OpNatGet(Request *r, const void *msg)
{
    const NetIndexRequest *req = msg;
    NetNatReply rep = {.status = ZUZU_OK};
    if (!NatEntryAt(req->index, &rep.entry))
        return ERR_NOENT;
    return ReplyMessage(r, &rep, sizeof(rep));
}

Err OpNatStats(Request *r, const void *msg)
{
    (void)msg;
    NetNatStatsReply rep = {.status = ZUZU_OK};
    NatStatsGet(&rep.stats);
    return ReplyMessage(r, &rep, sizeof(rep));
}
