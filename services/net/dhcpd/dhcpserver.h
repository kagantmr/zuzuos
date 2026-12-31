/*
 * This file is part of the MicroPython project, http://micropython.org/
 *
 * The MIT License (MIT)
 *
 * Copyright (c) 2018-2019 Damien P. George
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
#ifndef MICROPY_INCLUDED_LIB_NETUTILS_DHCPSERVER_H
#define MICROPY_INCLUDED_LIB_NETUTILS_DHCPSERVER_H

#include <net/nettypes.h>
#include <net/socket.h>
#include <stdbool.h>
#include <stdint.h>

#define DHCPS_BASE_IP (100)
#define DHCPS_MAX_IP (50)

/** @brief One address of the pool. */
typedef struct _dhcp_server_lease_t {
    uint8_t mac[6];  /**< Client holding it; all zero when free, all 0xff when declined. */
    uint16_t expiry; /**< Uptime in milliseconds when it ends, top 16 bits. */
} dhcp_server_lease_t;

/** @brief A DHCP server on one interface; addresses are in network byte order. */
typedef struct _dhcp_server_t {
    Ipv4Addr ip;                             /**< The server's own address. */
    Ipv4Addr nm;                             /**< Subnet mask. */
    Ipv4Addr dns;                            /**< DNS server to advertise, or 0 for none. */
    dhcp_server_lease_t lease[DHCPS_MAX_IP]; /**< The pool. */
    int sock;                                /**< UDP socket on the server port. */
    bool send_router;                        /**< Advertise ip as the default gateway. */
} dhcp_server_t;

/**
 * @brief Set up a server and open its socket on one interface.
 * @param[out] d       Server.
 * @param[in]  ifindex Interface to serve; packets from any other are ignored.
 * @param[in]  ip      The interface's address.
 * @param[in]  nm      The interface's subnet mask.
 * @return ZUZU_OK, or an error code.
 */
Err dhcp_server_init(dhcp_server_t *d, uint32_t ifindex, Ipv4Addr ip, Ipv4Addr nm);

/**
 * @brief Handle one packet and send the reply, if it gets one.
 * @param[in] d    Server.
 * @param[in] data Packet.
 * @param[in] len  Its length.
 */
void dhcp_server_process(dhcp_server_t *d, const void *data, uint32_t len);

/**
 * @brief Close a server's socket.
 * @param[in] d Server.
 */
void dhcp_server_deinit(dhcp_server_t *d);

#endif // MICROPY_INCLUDED_LIB_NETUTILS_DHCPSERVER_H
