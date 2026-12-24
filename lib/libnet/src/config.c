/**
 * @file
 * @brief Reading and changing netd's interfaces, routes and NAT.
 */

#include <net/config.h>
#include <string.h>

Err GetNetInterface(Handle netd, uint32_t index, NetIf *out)
{
    NetIndexRequest req = {.op = NET_IF_GET, .index = index};
    NetIfReply rep;
    TRY(CallService(netd, &req, sizeof(req), &rep, sizeof(rep)));
    *out = rep.nif;
    return ZUZU_OK;
}

Err FindNetInterface(Handle netd, const char *name, NetIf *out)
{
    for (uint32_t i = 0;; i = out->index + 1) {
        TRY(GetNetInterface(netd, i, out));
        if (strncmp(out->name, name, sizeof(out->name)) == 0)
            return ZUZU_OK;
    }
}

Err SetNetInterfaceAddr(Handle netd, uint32_t index, Ipv4Addr ip, uint32_t prefix_len,
                        Ipv4Addr gateway)
{
    NetIfAddrRequest req = {.op = NET_IF_SET_ADDR,
                            .index = index,
                            .ip = ip,
                            .prefix_len = prefix_len,
                            .gateway = gateway};
    return CallService(netd, &req, sizeof(req), NULL, 0);
}

Err SetNetInterfaceFlags(Handle netd, uint32_t index, uint32_t set, uint32_t clear)
{
    NetIfFlagsRequest req = {.op = NET_IF_SET_FLAGS, .index = index, .set = set, .clear = clear};
    return CallService(netd, &req, sizeof(req), NULL, 0);
}

Err SetNetInterfaceFilter(Handle netd, uint32_t index, const NicFilter *filter)
{
    NetIfFilterRequest req = {.op = NET_IF_SET_FILTER, .index = index, .filter = *filter};
    return CallService(netd, &req, sizeof(req), NULL, 0);
}

Err GetNetRoute(Handle netd, uint32_t index, NetRoute *out)
{
    NetIndexRequest req = {.op = NET_ROUTE_GET, .index = index};
    NetRouteReply rep;
    TRY(CallService(netd, &req, sizeof(req), &rep, sizeof(rep)));
    *out = rep.route;
    return ZUZU_OK;
}

Err AddNetRoute(Handle netd, const NetRoute *route)
{
    NetRouteRequest req = {.op = NET_ROUTE_ADD, .route = *route};
    return CallService(netd, &req, sizeof(req), NULL, 0);
}

Err DeleteNetRoute(Handle netd, Ipv4Addr dst, uint32_t prefix_len)
{
    NetRouteRequest req = {.op = NET_ROUTE_DEL, .route = {.dst = dst, .prefix_len = prefix_len}};
    return CallService(netd, &req, sizeof(req), NULL, 0);
}

Err GetNatEntry(Handle netd, uint32_t index, NetNatEntry *out)
{
    NetIndexRequest req = {.op = NET_NAT_GET, .index = index};
    NetNatReply rep;
    TRY(CallService(netd, &req, sizeof(req), &rep, sizeof(rep)));
    *out = rep.entry;
    return ZUZU_OK;
}

Err GetNatStats(Handle netd, NetNatStats *out)
{
    ProtoRequest req = {.op = NET_NAT_STATS};
    NetNatStatsReply rep;
    TRY(CallService(netd, &req, sizeof(req), &rep, sizeof(rep)));
    *out = rep.stats;
    return ZUZU_OK;
}
