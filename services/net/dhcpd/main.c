/**
 * @file
 * @brief DHCP server for one LAN interface: dhcpd [interface].
 */

#include "dhcpserver.h"
#include <msg/client.h>
#include <net/config.h>
#include <net/nettypes.h>
#include <net/socket.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "dhcpd"
#include <util/log.h>

/** @brief Interface served when none is named. */
#define DEFAULT_INTERFACE "pwire0"
/** @brief How often to look for the interface while it isn't ready, in milliseconds. */
#define LAN_POLL_MS 500
/** @brief Largest DHCP packet read; the rest of a longer one is dropped. */
#define PACKET_MAX 1024

/** @brief Wait until interface @p name exists and has an address. */
static Err WaitForLan(Handle netd, const char *name, NetIf *out)
{
    for (;;) {
        Err rc = FindNetInterface(netd, name, out);
        if (rc == ZUZU_OK && out->ip)
            return ZUZU_OK;
        if (rc != ZUZU_OK && rc != ERR_NOENT)
            return rc;
        Sleep(LAN_POLL_MS);
    }
}

/** @brief The first DNS server netd has on any interface, or 0. */
static Ipv4Addr FindDns(Handle netd)
{
    NetIf nif;
    for (uint32_t i = 0; GetNetInterface(netd, i, &nif) == ZUZU_OK; i = nif.index + 1) {
        if (nif.dns)
            return nif.dns;
    }
    return 0;
}

/** @brief Bring the server's addresses up to date with netd. */
static void RefreshConfig(Handle netd, const char *name, dhcp_server_t *d)
{
    NetIf lan;
    if (FindNetInterface(netd, name, &lan) == ZUZU_OK && lan.ip) {
        d->ip = lan.ip;
        d->nm = lan.netmask;
    }
    d->dns = FindDns(netd);
}

/** @brief Serve interface @p name; returns only on an error. */
static Err Serve(const char *name)
{
    static dhcp_server_t server;
    static uint8_t packet[PACKET_MAX];

    Handle netd;
    TRY(FindService(NET_SERVICE, TIMEOUT_INFINITE, &netd));
    NetIf lan;
    Err rc = WaitForLan(netd, name, &lan);
    if (rc == ZUZU_OK)
        rc = dhcp_server_init(&server, lan.index, lan.ip, lan.netmask);
    if (rc != ZUZU_OK) {
        CloseHandle(&netd);
        return rc;
    }
    LOG_INFO(LOG_TAG, "serving %s at %u.%u.%u.%u", name, IP4(lan.ip));

    for (;;) {
        uint32_t len = 0;
        rc = RecvSocketFrom(server.sock, packet, sizeof(packet), &len, NULL, NULL,
                            TIMEOUT_INFINITE);
        if (rc == ERR_TIMEOUT || rc == ERR_MALFORMED)
            continue;
        if (rc != ZUZU_OK)
            break;
        RefreshConfig(netd, name, &server);
        dhcp_server_process(&server, packet, len);
    }
    dhcp_server_deinit(&server);
    CloseHandle(&netd);
    return rc;
}

int main(int argc, char **argv)
{
    const char *name = argc > 1 ? argv[1] : DEFAULT_INTERFACE;
    Err rc = Serve(name);
    LOG_ERROR(LOG_TAG, "stopped serving %s: %s", name, StrToError(rc));
    return rc;
}
