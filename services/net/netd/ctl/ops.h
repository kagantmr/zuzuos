/**
 * @file ops.h
 *
 * @brief Handlers for the NET_* ops, which ifconfig, netctl and others call. All are OpFn.
 */

#ifndef NETD_OPS_H
#define NETD_OPS_H

#include <msg/server.h>
#include <proto/net.h>

/** @brief NET_IF_GET. */
Err OpIfGet(Request *r, const void *msg);
/** @brief NET_IF_SET_ADDR. */
Err OpIfSetAddr(Request *r, const void *msg);
/** @brief NET_IF_SET_FLAGS. */
Err OpIfSetFlags(Request *r, const void *msg);
/** @brief NET_IF_SET_FILTER. */
Err OpIfSetFilter(Request *r, const void *msg);
/** @brief NET_ROUTE_GET. */
Err OpRouteGet(Request *r, const void *msg);
/** @brief NET_ROUTE_ADD and NET_ROUTE_DEL. */
Err OpRouteChange(Request *r, const void *msg);
/** @brief NET_NAT_GET. */
Err OpNatGet(Request *r, const void *msg);
/** @brief NET_NAT_STATS. */
Err OpNatStats(Request *r, const void *msg);

#endif
