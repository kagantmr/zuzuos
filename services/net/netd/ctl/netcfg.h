/**
 * @file netcfg.h
 *
 * @brief netd's startup configuration: /system/net/<service>.cfg, or the defaults in netcfg.c.
 */

#ifndef NETD_NETCFG_H
#define NETD_NETCFG_H

#include "netif/netif.h"
#include <stdbool.h>
#include <stdint.h>

/** @brief Service path netd registers when its arguments give none. */
#define NETD_DEFAULT_SERVICE "/svc/netd"
/** @brief Number of routes a configuration can hold. */
#define NETCFG_ROUTES 8

/** @brief An IPv4 address constant in network byte order. */
#define CFG_IP(a, b, c, d)                                                                         \
    ((Ipv4Addr)(a) | (Ipv4Addr)(b) << 8 | (Ipv4Addr)(c) << 16 | (Ipv4Addr)(d) << 24)

/** @brief Settings of one interface. */
typedef struct {
    char name[NETIF_NAME_MAX]; /**< Interface name; empty in an unused entry. */
    Ipv4Addr ip;               /**< Static address, unused with NETD_IF_F_DHCP. */
    uint32_t prefix_len;       /**< Prefix length of ip. */
    uint32_t flags;            /**< NetdIfFlag bits in NETD_IF_F_SETTABLE. */
} NetCfgIf;

/** @brief One static route. */
typedef struct {
    char dev[NETIF_NAME_MAX]; /**< Interface it goes through; empty in an unused entry. */
    Ipv4Addr dst;             /**< Destination network. */
    uint32_t prefix_len;      /**< Prefix length of dst; 0 makes it a default route. */
    Ipv4Addr gateway;         /**< Next hop, or 0 when the network is on-link. */
} NetCfgRoute;

/** @brief A whole configuration. */
typedef struct {
    NetCfgIf ifs[NETIF_MAX];           /**< Interfaces, used entries first. */
    NetCfgRoute routes[NETCFG_ROUTES]; /**< Routes, used entries first. */
} NetCfg;

/** @brief Defaults for /svc/netd when the SD card has no file for it. */
extern const NetCfg netcfg_default;

/**
 * @brief Loads the configuration of @p service: its file on the SD card, else the defaults.
 *
 * Waits a short while for fsd. Bad lines in the file are logged and skipped.
 *
 * @param service Service path, e.g. "/svc/netd", which reads /system/net/netd.cfg.
 */
void NetCfgLoad(const char *service);

/**
 * @brief Settings for interface @p name.
 * @param name Interface name.
 * @return The entry, or NULL if the configuration does not mention it.
 */
const NetCfgIf *NetCfgFor(const char *name);

/**
 * @brief Adds the configured routes that go through @p nif.
 * @param nif Interface that was just configured.
 */
void NetCfgAddRoutes(NetInterface *nif);

#endif
