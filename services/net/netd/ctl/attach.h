/**
 * @file attach.h
 *
 * @brief Serves network drivers and brings their interfaces up: static address or DHCP.
 */

#ifndef NETD_ATTACH_H
#define NETD_ATTACH_H

#include <loop/loop.h>
#include <stdbool.h>

/**
 * @brief Records an "ifname=a.b.c.d/n" argument from netd's command line.
 * @param arg The argument.
 * @return false if it is malformed or the table is full.
 */
bool AttachParseStatic(const char *arg);

/**
 * @brief Starts the service that drivers attach to.
 * @param loop Loop to run on.
 * @param service Name of this netd; the drivers' name is made from it.
 * @return ZUZU_OK, or an error code.
 */
Err AttachStart(Loop *loop, const char *service);

#endif
