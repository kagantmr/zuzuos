/**
 * @file
 * @brief Reading and changing netd's interfaces, routes and NAT.
 */

#include <net/config.h>
#include <string.h>

Err NetIfGet(Handle netd, uint32_t index, NetIf *out)
{
    NetIndexRequest req = {.op = NET_IF_GET, .index = index};
    NetIfReply rep;
    TRY(CallMsg(netd, &req, sizeof(req), &rep, sizeof(rep)));
    *out = rep.nif;
    return ZUZU_OK;
}

Err NetIfFind(Handle netd, const char *name, NetIf *out)
{
    for (uint32_t i = 0;; i = out->index + 1) {
        TRY(NetIfGet(netd, i, out));
        if (strncmp(out->name, name, sizeof(out->name)) == 0)
            return ZUZU_OK;
    }
}

Err NetIfSetAddr(Handle netd, uint32_t index, Ipv4Addr ip, uint32_t prefix_len, Ipv4Addr gateway)
{
    NetIfAddrRequest req = {.op = NET_IF_SET_ADDR,
                            .index = index,
                            .ip = ip,
                            .prefix_len = prefix_len,
                            .gateway = gateway};
    return CallMsg(netd, &req, sizeof(req), NULL, 0);
}

Err NetIfSetFlags(Handle netd, uint32_t index, uint32_t set, uint32_t clear)
{
    NetIfFlagsRequest req = {.op = NET_IF_SET_FLAGS, .index = index, .set = set, .clear = clear};
    return CallMsg(netd, &req, sizeof(req), NULL, 0);
}

Err NetIfSetFilter(Handle netd, uint32_t index, const NicFilter *filter)
{
    NetIfFilterRequest req = {.op = NET_IF_SET_FILTER, .index = index, .filter = *filter};
    return CallMsg(netd, &req, sizeof(req), NULL, 0);
}

Err NetRouteGet(Handle netd, uint32_t index, NetRoute *out)
{
    NetIndexRequest req = {.op = NET_ROUTE_GET, .index = index};
    NetRouteReply rep;
    TRY(CallMsg(netd, &req, sizeof(req), &rep, sizeof(rep)));
    *out = rep.route;
    return ZUZU_OK;
}

Err NetRouteAdd(Handle netd, const NetRoute *route)
{
    NetRouteRequest req = {.op = NET_ROUTE_ADD, .route = *route};
    return CallMsg(netd, &req, sizeof(req), NULL, 0);
}

Err NetRouteDel(Handle netd, Ipv4Addr dst, uint32_t prefix_len)
{
    NetRouteRequest req = {.op = NET_ROUTE_DEL, .route = {.dst = dst, .prefix_len = prefix_len}};
    return CallMsg(netd, &req, sizeof(req), NULL, 0);
}

Err NetNatGet(Handle netd, uint32_t index, NetNatEntry *out)
{
    NetIndexRequest req = {.op = NET_NAT_GET, .index = index};
    NetNatReply rep;
    TRY(CallMsg(netd, &req, sizeof(req), &rep, sizeof(rep)));
    *out = rep.entry;
    return ZUZU_OK;
}

Err NetNatGetStats(Handle netd, NetNatStats *out)
{
    ProtoRequest req = {.op = NET_NAT_STATS};
    NetNatStatsReply rep;
    TRY(CallMsg(netd, &req, sizeof(req), &rep, sizeof(rep)));
    *out = rep.stats;
    return ZUZU_OK;
}
