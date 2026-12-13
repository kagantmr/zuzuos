/**
 * @file attach.h
 *
 * @brief Brings an interface up once its driver has attached: static address or DHCP.
 */

#ifndef NETD_ATTACH_H
#define NETD_ATTACH_H

#include "config/ctl.h"
#include <stdbool.h>

/**
 * @brief Records an "ifname=a.b.c.d/n" argument from netd's command line.
 * @param arg The argument.
 * @return false if it is malformed or the table is full.
 */
bool AttachParseStatic(const char *arg);

/**
 * @brief tcpip side of a driver handshake: installs the rings the ctl thread mapped, then
 *        configures the interface.
 * @param a The attach message the ctl thread queued.
 */
void AttachApply(const CtlAttach *a);

#endif
