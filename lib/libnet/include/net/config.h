/**
 * @file
 * @brief Reading and changing netd's interfaces, routes and NAT.
 *
 * Every function takes a netd's port, from FindService() with NET_SERVICE or another netd's name.
 */

#ifndef NET_CONFIG_H
#define NET_CONFIG_H

#include <msg/client.h>
#include <net/nettypes.h>
#include <proto/net.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Reads the first interface at slot @p index or later.
 *
 * To walk them all, start at 0 and go on with the returned index plus one.
 *
 * @param[in]  netd  netd's port.
 * @param[in]  index Slot.
 * @param[out] out   Receives the interface.
 * @return ZUZU_OK, ERR_NOENT past the last one, or another error code.
 */
Err GetNetInterface(Handle netd, uint32_t index, NetIf *out);

/**
 * @brief Reads the interface with a given name.
 *
 * @param[in]  netd netd's port.
 * @param[in]  name Name, e.g. "eth0".
 * @param[out] out  Receives the interface.
 * @return ZUZU_OK, ERR_NOENT if there is none, or another error code.
 */
Err FindNetInterface(Handle netd, const char *name, NetIf *out);

/**
 * @brief Sets an interface's address and default gateway.
 *
 * @param[in] netd       netd's port.
 * @param[in] index      Slot.
 * @param[in] ip         Address, or 0 to clear it.
 * @param[in] prefix_len Subnet prefix length.
 * @param[in] gateway    Default gateway through this interface, or 0 for none.
 * @return ZUZU_OK, ERR_BUSY while DHCP is on, or another error code.
 */
Err SetNetInterfaceAddr(Handle netd, uint32_t index, Ipv4Addr ip, uint32_t prefix_len,
                        Ipv4Addr gateway);

/**
 * @brief Changes an interface's flags.
 *
 * @param[in] netd  netd's port.
 * @param[in] index Slot.
 * @param[in] set   NET_IF_F_SETTABLE bits to turn on.
 * @param[in] clear NET_IF_F_SETTABLE bits to turn off.
 * @return ZUZU_OK, or an error code.
 */
Err SetNetInterfaceFlags(Handle netd, uint32_t index, uint32_t set, uint32_t clear);

/**
 * @brief Replaces an interface's receive filter.
 *
 * @param[in] netd   netd's port.
 * @param[in] index  Slot.
 * @param[in] filter New filter.
 * @return ZUZU_OK, or an error code.
 */
Err SetNetInterfaceFilter(Handle netd, uint32_t index, const NicFilter *filter);

/**
 * @brief Reads one route.
 *
 * @param[in]  netd  netd's port.
 * @param[in]  index Position in lookup order.
 * @param[out] out   Receives the route.
 * @return ZUZU_OK, ERR_NOENT past the last one, or another error code.
 */
Err GetNetRoute(Handle netd, uint32_t index, NetRoute *out);

/**
 * @brief Adds a static route, or replaces the one it matches.
 *
 * @param[in] netd  netd's port.
 * @param[in] route Route; its origin is ignored.
 * @return ZUZU_OK, or an error code.
 */
Err AddNetRoute(Handle netd, const NetRoute *route);

/**
 * @brief Deletes the static routes to a network.
 *
 * @param[in] netd       netd's port.
 * @param[in] dst        Network.
 * @param[in] prefix_len Its prefix length.
 * @return ZUZU_OK, ERR_NOENT if there are none, or another error code.
 */
Err DeleteNetRoute(Handle netd, Ipv4Addr dst, uint32_t prefix_len);

/**
 * @brief Reads the first NAT session at slot @p index or later; walk them as with
 * GetNetInterface().
 *
 * @param[in]  netd  netd's port.
 * @param[in]  index Slot.
 * @param[out] out   Receives the session.
 * @return ZUZU_OK, ERR_NOENT past the last one, or another error code.
 */
Err GetNatEntry(Handle netd, uint32_t index, NetNatEntry *out);

/**
 * @brief Reads the NAT counters.
 *
 * @param[in]  netd netd's port.
 * @param[out] out  Receives the counters.
 * @return ZUZU_OK, or an error code.
 */
Err GetNatStats(Handle netd, NetNatStats *out);

#ifdef __cplusplus
}
#endif

#endif /* NET_CONFIG_H */
