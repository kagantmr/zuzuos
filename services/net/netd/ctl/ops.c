#include "ctl/ops.h"
#include "ctl/ctl.h"
#include "base/globals.h"
#include "ipv4/arp.h"
#include "ipv4/dhcp.h"
#include "ipv4/nat.h"
#include "ipv4/route.h"
#include "netif/netif.h"
#include <net/protocols/netd.h>
#include <net/protocols/nic.h>
#include <string.h>
#include <util/log.h>
#include <zuzu/msg.h>
#include <zuzu/zuzu.h>

/** @brief Publish @p req in @p nif's control block and tell its driver to apply it. */
static Err SetRxFilter(NetInterface *nif, const NetdRxFilter *req)
{
    NicCntlBlock *cntl = nif->drv.cntl;
    for (uint32_t i = 0; i < req->mcast_count; i++)
        for (uint32_t b = 0; b < MAC_ADDR_LEN; b++)
            cntl->mcast[i][b] = req->mcast[i][b];
    cntl->mcast_count = req->mcast_count;
    cntl->flags = req->flags & (NIC_CNTL_PROMISC | NIC_CNTL_ALLMULTI);
    return Signal(nif->drv.doorbell, NIC_DOORBELL_CNTL, false);
}

/** @brief First attached interface at slot @p start or later, then lo, or NULL. */
static NetInterface *NetifFrom(unsigned start)
{
    for (unsigned i = start; i < NETIF_MAX; i++)
        if (NetifAttached(&netifs[i]))
            return &netifs[i];
    return start <= NETIF_MAX ? &netif_lo : NULL;
}

/** @brief Bumped on every address or flag change; NETD_GET_NETIF reports it. */
static uint32_t g_config_gen;

/** @brief Whether the sender of @p call may change interface config; every caller is root for now. */
static bool NetdMayConfigure(const PortWaitResult *call)
{
    (void)call;
    return true;
}

/** @brief The configurable interface in slot @p index, or NULL. */
static NetInterface *NetifAt(unsigned index)
{
    return index < NETIF_MAX && NetifAttached(&netifs[index]) ? &netifs[index] : NULL;
}

/** @brief Apply a NETD_IF_SET_ADDR request to @p nif. */
static Err SetAddr(NetInterface *nif, const NetdSetAddr *req)
{
    if (nif->flags & NETD_IF_F_DHCP)
        return ERR_BUSY;
    if (req->prefix_len > 32)
        return ERR_BADARG;

    ArpFlush(nif);
    nif->ip = req->ip;
    nif->netmask = req->ip ? Ipv4PrefixMask(req->prefix_len) : 0;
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

/** @brief Apply a NETD_IF_SET_FLAGS request to @p nif. */
static Err SetFlags(NetInterface *nif, const NetdSetFlags *req)
{
    if ((req->set | req->clear) & ~(uint32_t)NETD_IF_F_SETTABLE)
        return ERR_BADARG;
    uint32_t flags = (nif->flags | req->set) & ~req->clear;
    uint32_t changed = flags ^ nif->flags;

    if (changed & NETD_IF_F_DHCP) {
        if (flags & NETD_IF_F_DHCP) {
            ArpFlush(nif);
            DhcpStart(nif);
        } else {
            DhcpStop(nif);
        }
    }
    nif->flags = (nif->flags & ~(uint32_t)NETD_IF_F_FORWARD) | (flags & NETD_IF_F_FORWARD);
    nif->flags = (nif->flags & ~(uint32_t)NETD_IF_F_NAT) | (flags & NETD_IF_F_NAT);
    if (changed) {
        g_config_gen++;
        LOG_INFO(LOG_TAG, "%s: flags 0x%x", nif->name, nif->flags);
    }
    return ZUZU_OK;
}

/** @brief Apply a NETD_ROUTE_ADD or NETD_ROUTE_DEL request. */
static Err SetRoute(uint8_t op, const NetdRouteReq *req)
{
    if (req->prefix_len > 32)
        return ERR_BADARG;
    if (op == NETD_ROUTE_DEL) {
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
        if (!RouteAdd(req->dst, (uint8_t)req->prefix_len, req->gateway, nif,
                      (uint16_t)req->metric, ROUTE_STATIC))
            return ERR_BUFFULL;
    }
    g_config_gen++;
    LOG_INFO(LOG_TAG, "route %s %u.%u.%u.%u/%u", op == NETD_ROUTE_DEL ? "del" : "add",
             IP4(req->dst), (unsigned)req->prefix_len);
    return ZUZU_OK;
}

/** @brief Closes @p granted, if any, and replies with @p err alone. */
static void CtlReject(Err err, Handle granted)
{
    if (granted >= 0)
        HandleClose(granted);
    MsgWrite(&err, sizeof(err));
    CtlReply(sizeof(err), -1);
}

void OpsHandleCall(const PortWaitResult *call)
{
    uint8_t op = call->xlen >= 1 ? *(const uint8_t *)GetMessageBox() : 0;
    switch (op) {
    case NETD_GET_NETIF: {
        if (call->granted >= 0)
            HandleClose(call->granted);

        unsigned start = call->xlen >= 2 ? ((const uint8_t *)GetMessageBox())[1] : 0;
        NetInterface *nif = NetifFrom(start);
        if (!nif) {
            CtlReject(ERR_NOENT, -1);
            return;
        }

        const NicStatsBlock *stats = nif->drv.stats;
        const NicCntlBlock *cntl = nif->drv.cntl;
        NetdNetif out = {.index = nif->index,
                         .ip = nif->ip,
                         .netmask = nif->netmask,
                         .gateway = RouteGateway(nif),
                         .dns = nif->dns,
                         .link_up = !stats->link_down,
                         .rx_flags = cntl->flags,
                         .flags = nif->flags,
                         .config_gen = g_config_gen};
        memcpy(out.mac, nif->mac, sizeof(out.mac));
        strncpy(out.name, nif->name, sizeof(out.name) - 1);
        for (int i = 0; i < NIC_STAT_COUNT; i++)
            out.stat[i] = stats->stat[i];
        out.mcast_count = cntl->mcast_count > NIC_MCAST_MAX ? NIC_MCAST_MAX : cntl->mcast_count;
        for (uint32_t i = 0; i < out.mcast_count; i++)
            for (uint32_t b = 0; b < MAC_ADDR_LEN; b++)
                out.mcast[i][b] = cntl->mcast[i][b];
        MsgWrite(&out, sizeof(out));
        CtlReply(sizeof(out), -1);
    } break;
    case NETD_SET_RXFILTER: {
        if (call->granted >= 0)
            HandleClose(call->granted);

        Err rc = ZUZU_OK;
        NetdRxFilter req;
        if (call->xlen < sizeof(req)) {
            rc = ERR_BADARG;
        } else {
            memcpy(&req, GetMessageBox(), sizeof(req));
            if (!NetdMayConfigure(call))
                rc = ERR_NOPERM;
            else if (!NetifAt(req.index))
                rc = ERR_NOENT;
            else if (req.mcast_count > NIC_MCAST_MAX)
                rc = ERR_BADARG;
            else
                rc = SetRxFilter(&netifs[req.index], &req);
        }
        MsgWrite(&rc, sizeof(rc));
        CtlReply(sizeof(rc), -1);
    } break;
    case NETD_IF_SET_ADDR:
    case NETD_IF_SET_FLAGS: {
        if (call->granted >= 0)
            HandleClose(call->granted);

        Err rc;
        NetInterface *nif = NULL;
        size_t need = op == NETD_IF_SET_ADDR ? sizeof(NetdSetAddr) : sizeof(NetdSetFlags);
        if (call->xlen < need)
            rc = ERR_BADARG;
        else if (!NetdMayConfigure(call))
            rc = ERR_NOPERM;
        else if (!(nif = NetifAt(((const uint8_t *)GetMessageBox())[3])))
            rc = ERR_NOENT;
        else if (op == NETD_IF_SET_ADDR) {
            NetdSetAddr req;
            memcpy(&req, GetMessageBox(), sizeof(req));
            rc = SetAddr(nif, &req);
        } else {
            NetdSetFlags req;
            memcpy(&req, GetMessageBox(), sizeof(req));
            rc = SetFlags(nif, &req);
        }
        MsgWrite(&rc, sizeof(rc));
        CtlReply(sizeof(rc), -1);
    } break;
    case NETD_ROUTE_GET: {
        if (call->granted >= 0)
            HandleClose(call->granted);

        unsigned index = call->xlen >= sizeof(NetdGetRoute) ? ((const uint8_t *)GetMessageBox())[3] : 0;
        const Route *r = RouteAt(index);
        if (!r) {
            CtlReject(ERR_NOENT, -1);
            return;
        }
        NetdRoute out = {.dst = r->dst,
                         .prefix_len = r->prefix_len,
                         .gateway = r->gateway,
                         .ifindex = r->nif->index,
                         .metric = r->metric,
                         .origin = r->origin};
        MsgWrite(&out, sizeof(out));
        CtlReply(sizeof(out), -1);
    } break;
    case NETD_ROUTE_ADD:
    case NETD_ROUTE_DEL: {
        if (call->granted >= 0)
            HandleClose(call->granted);

        Err rc;
        NetdRouteReq req;
        if (call->xlen < sizeof(req)) {
            rc = ERR_BADARG;
        } else if (!NetdMayConfigure(call)) {
            rc = ERR_NOPERM;
        } else {
            memcpy(&req, GetMessageBox(), sizeof(req));
            rc = SetRoute(op, &req);
        }
        MsgWrite(&rc, sizeof(rc));
        CtlReply(sizeof(rc), -1);
    } break;
    case NETD_NAT_GET: {
        if (call->granted >= 0)
            HandleClose(call->granted);

        NetdGetNat req = {0};
        if (call->xlen >= sizeof(req))
            memcpy(&req, GetMessageBox(), sizeof(req));
        NetdNatEntry out;
        if (!NatEntryAt(req.index, &out)) {
            CtlReject(ERR_NOENT, -1);
            return;
        }
        MsgWrite(&out, sizeof(out));
        CtlReply(sizeof(out), -1);
    } break;
    case NETD_NAT_STATS: {
        if (call->granted >= 0)
            HandleClose(call->granted);

        NetdNatStats out;
        NatStatsGet(&out);
        MsgWrite(&out, sizeof(out));
        CtlReply(sizeof(out), -1);
    } break;
    default: {
        CtlReject(ERR_NOSYS, call->granted);
        return;
    }
    }
}
