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

// For DHCP specs see:
//  https://www.ietf.org/rfc/rfc2131.txt
//  https://tools.ietf.org/html/rfc2132 -- DHCP Options and BOOTP Vendor Extensions

#include <string.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

#include "dhcpserver.h"

#define LOG_TAG "dhcpd"
#include <util/log.h>

#define DHCPDISCOVER    (1)
#define DHCPOFFER       (2)
#define DHCPREQUEST     (3)
#define DHCPDECLINE     (4)
#define DHCPACK         (5)
#define DHCPNACK        (6)
#define DHCPRELEASE     (7)
#define DHCPINFORM      (8)

#define DHCP_OPT_PAD                (0)
#define DHCP_OPT_SUBNET_MASK        (1)
#define DHCP_OPT_ROUTER             (3)
#define DHCP_OPT_DNS                (6)
#define DHCP_OPT_HOST_NAME          (12)
#define DHCP_OPT_REQUESTED_IP       (50)
#define DHCP_OPT_IP_LEASE_TIME      (51)
#define DHCP_OPT_MSG_TYPE           (53)
#define DHCP_OPT_SERVER_ID          (54)
#define DHCP_OPT_PARAM_REQUEST_LIST (55)
#define DHCP_OPT_MAX_MSG_SIZE       (57)
#define DHCP_OPT_VENDOR_CLASS_ID    (60)
#define DHCP_OPT_CLIENT_ID          (61)
#define DHCP_OPT_END                (255)

#define PORT_DHCP_SERVER (67)
#define PORT_DHCP_CLIENT (68)

#define DEFAULT_LEASE_TIME_S (12 * 60 * 60) // in seconds
#define DECLINE_TIME_S (60 * 60) // how long a declined address is kept back

#define MAC_LEN (6)
#define MAC_NONE "\x00\x00\x00\x00\x00\x00"
#define MAC_DECLINED "\xff\xff\xff\xff\xff\xff"

#define BOOTREQUEST (1)
#define BOOTREPLY (2)
#define DHCP_COOKIE "\x63\x82\x53\x63"
#define DHCP_COOKIE_LEN (4)

typedef struct {
    uint8_t op; // message opcode
    uint8_t htype; // hardware address type
    uint8_t hlen; // hardware address length
    uint8_t hops;
    uint32_t xid; // transaction id, chosen by client
    uint16_t secs; // client seconds elapsed
    uint16_t flags;
    uint8_t ciaddr[4]; // client IP address
    uint8_t yiaddr[4]; // your IP address
    uint8_t siaddr[4]; // next server IP address
    uint8_t giaddr[4]; // relay agent IP address
    uint8_t chaddr[16]; // client hardware address
    uint8_t sname[64]; // server host name
    uint8_t file[128]; // boot file name
    uint8_t options[312]; // optional parameters, variable, starts with magic
} dhcp_msg_t;

/** @brief Find the value of an option of exactly want_len bytes; NULL if it is absent or malformed. */
static const uint8_t *opt_find(const uint8_t *opt, const uint8_t *end, uint8_t cmd, uint8_t want_len) {
    while (opt < end && *opt != DHCP_OPT_END) {
        if (*opt == DHCP_OPT_PAD) {
            opt++;
            continue;
        }
        if (end - opt < 2 || end - opt < 2 + opt[1]) {
            return NULL;
        }
        if (opt[0] == cmd) {
            return opt[1] == want_len ? opt + 2 : NULL;
        }
        opt += 2 + opt[1];
    }
    return NULL;
}

/** @brief Append an option of n bytes. */
static void opt_write_n(uint8_t **opt, uint8_t cmd, size_t n, const void *data) {
    uint8_t *o = *opt;
    *o++ = cmd;
    *o++ = n;
    memcpy(o, data, n);
    *opt = o + n;
}

/** @brief Append a one-byte option. */
static void opt_write_u8(uint8_t **opt, uint8_t cmd, uint8_t val) {
    uint8_t *o = *opt;
    *o++ = cmd;
    *o++ = 1;
    *o++ = val;
    *opt = o;
}

/** @brief Append a 32-bit option, given in host byte order. */
static void opt_write_u32(uint8_t **opt, uint8_t cmd, uint32_t val) {
    uint8_t *o = *opt;
    *o++ = cmd;
    *o++ = 4;
    *o++ = val >> 24;
    *o++ = val >> 16;
    *o++ = val >> 8;
    *o++ = val;
    *opt = o;
}

/** @brief The pool slot of an address, or -1 if this server can't lease it. */
static int lease_find(const dhcp_server_t *d, const uint8_t *ip) {
    if (memcmp(ip, &d->ip, 3) != 0 || memcmp(ip, &d->ip, 4) == 0) {
        return -1;
    }
    int yi = ip[3] - DHCPS_BASE_IP;
    return yi >= 0 && yi < DHCPS_MAX_IP ? yi : -1;
}

/** @brief The expiry of a lease that starts now and lasts secs seconds. */
static uint16_t lease_expiry(uint32_t secs) {
    return ((uint32_t)GetUptimeMs() + secs * 1000) >> 16;
}

/** @brief Send a finished reply to the client: at the address it already has, or by broadcast. */
static void send_reply(dhcp_server_t *d, const dhcp_msg_t *msg, const uint8_t *end) {
    Ipv4Addr dest;
    memcpy(&dest, msg->ciaddr, 4);
    if (dest == 0) {
        dest = 0xffffffff;
    }
    Err rc = SendSocketTo(d->sock, dest, PORT_DHCP_CLIENT, msg, end - (const uint8_t *)msg);
    if (rc != ZUZU_OK) {
        LOG_WARN(LOG_TAG, "Couldn't send reply: %s", StrToError(rc));
    }
}

/** @brief Refuse the request in msg, so that the client starts over. */
static void send_nak(dhcp_server_t *d, dhcp_msg_t *msg) {
    memset(msg->ciaddr, 0, 4);
    memset(msg->yiaddr, 0, 4);
    uint8_t *opt = msg->options + DHCP_COOKIE_LEN;
    opt_write_u8(&opt, DHCP_OPT_MSG_TYPE, DHCPNACK);
    opt_write_n(&opt, DHCP_OPT_SERVER_ID, 4, &d->ip);
    *opt++ = DHCP_OPT_END;
    send_reply(d, msg, opt);
}

void dhcp_server_process(dhcp_server_t *d, const void *data, uint32_t len) {
    // This is around 548 bytes
    dhcp_msg_t dhcp_msg;

    #define DHCP_MIN_SIZE (240 + 3)
    if (len < DHCP_MIN_SIZE) {
        return;
    }

    memset(&dhcp_msg, 0, sizeof(dhcp_msg));
    if (len > sizeof(dhcp_msg)) {
        len = sizeof(dhcp_msg);
    }
    memcpy(&dhcp_msg, data, len);

    if (dhcp_msg.op != BOOTREQUEST || dhcp_msg.hlen != MAC_LEN ||
        (dhcp_msg.chaddr[0] & 1) != 0 || memcmp(dhcp_msg.chaddr, MAC_NONE, MAC_LEN) == 0 ||
        memcmp(dhcp_msg.options, DHCP_COOKIE, DHCP_COOKIE_LEN) != 0) {
        return;
    }

    uint8_t *opt = dhcp_msg.options + DHCP_COOKIE_LEN;
    const uint8_t *end = (const uint8_t *)&dhcp_msg + len;
    const uint8_t *type = opt_find(opt, end, DHCP_OPT_MSG_TYPE, 1);
    if (type == NULL) {
        return;
    }
    const uint8_t *server_id = opt_find(opt, end, DHCP_OPT_SERVER_ID, 4);
    if (server_id != NULL && memcmp(server_id, &d->ip, 4) != 0) {
        // Meant for another server
        return;
    }
    const uint8_t *req_ip = opt_find(opt, end, DHCP_OPT_REQUESTED_IP, 4);

    dhcp_msg.op = BOOTREPLY;
    memcpy(&dhcp_msg.yiaddr, &d->ip, 4);

    switch (*type) {
        case DHCPDISCOVER: {
            int yi = DHCPS_MAX_IP;
            for (int i = 0; i < DHCPS_MAX_IP; ++i) {
                dhcp_msg.yiaddr[3] = DHCPS_BASE_IP + i;
                if (lease_find(d, dhcp_msg.yiaddr) < 0) {
                    continue;
                }
                if (memcmp(d->lease[i].mac, dhcp_msg.chaddr, MAC_LEN) == 0) {
                    // MAC match, use this IP address
                    yi = i;
                    break;
                }
                if (yi == DHCPS_MAX_IP) {
                    // Look for a free IP address
                    if (memcmp(d->lease[i].mac, MAC_NONE, MAC_LEN) == 0) {
                        // IP available
                        yi = i;
                    }
                    uint32_t expiry = (uint32_t)d->lease[i].expiry << 16 | 0xffff;
                    if ((int32_t)(expiry - (uint32_t)GetUptimeMs()) < 0) {
                        // IP expired, reuse it
                        memset(d->lease[i].mac, 0, MAC_LEN);
                        yi = i;
                    }
                }
            }
            if (yi == DHCPS_MAX_IP) {
                // No more IP addresses left
                return;
            }
            dhcp_msg.yiaddr[3] = DHCPS_BASE_IP + yi;
            opt_write_u8(&opt, DHCP_OPT_MSG_TYPE, DHCPOFFER);
            break;
        }

        case DHCPREQUEST: {
            int yi = lease_find(d, req_ip != NULL ? req_ip : dhcp_msg.ciaddr);
            if (yi < 0) {
                send_nak(d, &dhcp_msg);
                return;
            }
            if (memcmp(d->lease[yi].mac, dhcp_msg.chaddr, MAC_LEN) == 0) {
                // MAC match, ok to use this IP address
            } else if (memcmp(d->lease[yi].mac, MAC_NONE, MAC_LEN) == 0) {
                // IP unused, ok to use this IP address
                memcpy(d->lease[yi].mac, dhcp_msg.chaddr, MAC_LEN);
            } else {
                // IP already in use
                send_nak(d, &dhcp_msg);
                return;
            }
            d->lease[yi].expiry = lease_expiry(DEFAULT_LEASE_TIME_S);
            dhcp_msg.yiaddr[3] = DHCPS_BASE_IP + yi;
            opt_write_u8(&opt, DHCP_OPT_MSG_TYPE, DHCPACK);
            LOG_INFO(LOG_TAG, "client connected: MAC=%02x:%02x:%02x:%02x:%02x:%02x IP=%u.%u.%u.%u",
                dhcp_msg.chaddr[0], dhcp_msg.chaddr[1], dhcp_msg.chaddr[2], dhcp_msg.chaddr[3], dhcp_msg.chaddr[4], dhcp_msg.chaddr[5],
                dhcp_msg.yiaddr[0], dhcp_msg.yiaddr[1], dhcp_msg.yiaddr[2], dhcp_msg.yiaddr[3]);
            break;
        }

        case DHCPDECLINE: {
            int yi = req_ip != NULL ? lease_find(d, req_ip) : -1;
            if (yi >= 0 && memcmp(d->lease[yi].mac, dhcp_msg.chaddr, MAC_LEN) == 0) {
                memcpy(d->lease[yi].mac, MAC_DECLINED, MAC_LEN);
                d->lease[yi].expiry = lease_expiry(DECLINE_TIME_S);
                LOG_WARN(LOG_TAG, "%u.%u.%u.%u is already in use, keeping it back",
                    req_ip[0], req_ip[1], req_ip[2], req_ip[3]);
            }
            return;
        }

        default:
            return;
    }

    opt_write_n(&opt, DHCP_OPT_SERVER_ID, 4, &d->ip);
    opt_write_n(&opt, DHCP_OPT_SUBNET_MASK, 4, &d->nm);
    if (d->send_router) {
        opt_write_n(&opt, DHCP_OPT_ROUTER, 4, &d->ip); // aka gateway; can have multiple addresses
    }
    if (d->dns != 0) {
        opt_write_n(&opt, DHCP_OPT_DNS, 4, &d->dns);
    }
    opt_write_u32(&opt, DHCP_OPT_IP_LEASE_TIME, DEFAULT_LEASE_TIME_S);
    *opt++ = DHCP_OPT_END;
    send_reply(d, &dhcp_msg, opt);
}

Err dhcp_server_init(dhcp_server_t *d, uint32_t ifindex, Ipv4Addr ip, Ipv4Addr nm) {
    memset(d, 0, sizeof(*d));
    d->ip = ip;
    d->nm = nm;
    d->send_router = true;

    Err rc = OpenSocket(SOCK_KIND_UDP, &d->sock);
    if (rc != ZUZU_OK) {
        return rc;
    }
    rc = SetSocketOption(d->sock, SOCK_OPT_IF_STRONG, ifindex);
    if (rc == ZUZU_OK) {
        rc = SetSocketOption(d->sock, SOCK_OPT_BROADCAST, 1);
    }
    if (rc == ZUZU_OK) {
        rc = BindSocket(d->sock, PORT_DHCP_SERVER);
    }
    if (rc != ZUZU_OK) {
        CloseSocket(d->sock);
    }
    return rc;
}

void dhcp_server_deinit(dhcp_server_t *d) {
    CloseSocket(d->sock);
}
