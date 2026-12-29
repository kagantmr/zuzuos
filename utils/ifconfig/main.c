#include <net/config.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zuzu/zuzu.h>

#define WAIT_STEP_MS 100U

/** @brief Parse "aa:bb:cc:dd:ee:ff" into @p mac; false if it is not a MAC address. */
static bool ParseMac(const char *s, MacAddr mac)
{
    for (int i = 0; i < MAC_ADDR_LEN; i++) {
        unsigned v = 0;
        int digits = 0;
        for (; digits < 2; digits++, s++) {
            char c = *s;
            unsigned d = c >= '0' && c <= '9'   ? (unsigned)(c - '0')
                         : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10)
                         : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A' + 10)
                                                : 16u;
            if (d == 16u)
                break;
            v = v * 16 + d;
        }
        if (digits == 0 || *s != (i == MAC_ADDR_LEN - 1 ? '\0' : ':'))
            return false;
        mac[i] = (uint8_t)v;
        if (i < MAC_ADDR_LEN - 1)
            s++;
    }
    return true;
}

#define USAGE                                                                                      \
    "usage: ifconfig [-S netd-service] [ifname [a.b.c.d/n [gw a.b.c.d] | 0 | dhcp on|off |\n"      \
    "                forward on|off | nat on|off  | promisc|allmulti on|off | mcast [mac ...]] "   \
    "|\n"                                                                                          \
    "                wait <seconds>]\n"

/** @brief Apply "a.b.c.d/n [gw a.b.c.d]" or "0" (clear) to @p nif's address. */
static Err SetAddress(Handle netd, const NetIf *nif, int argc, char **argv)
{
    Ipv4Addr ip = 0, gateway = 0;
    uint32_t prefix_len = 0;
    bool clear = !strcmp(argv[1], "0");
    if (!clear && !ParseIpv4Cidr(argv[1], &ip, &prefix_len)) {
        printf(USAGE);
        return ERR_BADARG;
    }
    if (argc == 4 && !strcmp(argv[2], "gw") && !clear) {
        if (!ParseIpv4(argv[3], &gateway)) {
            printf("ifconfig: bad gateway %s\n", argv[3]);
            return ERR_BADARG;
        }
    } else if (argc != 2) {
        printf(USAGE);
        return ERR_BADARG;
    }
    return SetNetInterfaceAddr(netd, nif->index, ip, prefix_len, gateway);
}

/** @brief Apply "dhcp on|off" or "forward on|off" to @p nif's flags. */
static Err SetFlag(Handle netd, const NetIf *nif, uint32_t bit, int argc, char **argv)
{
    bool on = argc == 3 && !strcmp(argv[2], "on");
    if (argc != 3 || (!on && strcmp(argv[2], "off"))) {
        printf(USAGE);
        return ERR_BADARG;
    }
    return SetNetInterfaceFlags(netd, nif->index, on ? bit : 0, on ? 0 : bit);
}

/** @brief Apply "promisc on|off", "allmulti on|off" or "mcast [mac...]" on top of the current
 * filter. */
static Err SetFilter(Handle netd, const NetIf *nif, int argc, char **argv)
{
    NicFilter filter = nif->filter;
    if (!strcmp(argv[1], "mcast")) {
        if (argc - 2 > NIC_MCAST_MAX) {
            printf("ifconfig: at most %d multicast addresses\n", NIC_MCAST_MAX);
            return ERR_BADARG;
        }
        filter.mcast_count = 0;
        for (int i = 2; i < argc; i++) {
            if (!ParseMac(argv[i], filter.mcast[filter.mcast_count++]) ||
                !(filter.mcast[filter.mcast_count - 1][0] & 1)) {
                printf("ifconfig: '%s' is not a multicast MAC address\n", argv[i]);
                return ERR_BADARG;
            }
        }
    } else {
        uint32_t bit = !strcmp(argv[1], "promisc")    ? NIC_FILTER_PROMISC
                       : !strcmp(argv[1], "allmulti") ? NIC_FILTER_ALLMULTI
                                                      : 0;
        bool on = argc == 3 && !strcmp(argv[2], "on");
        if (!bit || argc != 3 || (!on && strcmp(argv[2], "off"))) {
            printf(USAGE);
            return ERR_BADARG;
        }
        filter.flags = on ? (filter.flags | bit) : (filter.flags & ~bit);
    }

    return SetNetInterfaceFilter(netd, nif->index, &filter);
}

/** @brief Print one interface's configuration and counters. */
static void PrintNetif(const NetIf *n)
{
    printf("%s\n", n->name);
    printf("  MAC      %02x:%02x:%02x:%02x:%02x:%02x\n", n->mac[0], n->mac[1], n->mac[2], n->mac[3],
           n->mac[4], n->mac[5]);
    printf("  IP       %u.%u.%u.%u\n", IP4(n->ip));
    printf("  NETMASK  %u.%u.%u.%u\n", IP4(n->netmask));
    printf("  GATEWAY  %u.%u.%u.%u\n", IP4(n->gateway));
    printf("  DNS      %u.%u.%u.%u\n", IP4(n->dns));
    printf("  LINK     %s\n", n->link_up ? "up" : "down");
    printf("  FLAGS    %s%s%s%s\n", n->flags & NET_IF_F_DHCP ? "dhcp " : "static ",
           n->flags & NET_IF_F_FORWARD ? "forward " : "", n->flags & NET_IF_F_NAT ? "nat " : "",
           n->flags & NET_IF_F_LOOPBACK ? "loopback" : "");
    printf("  FILTER   %s%s%u multicast\n", n->filter.flags & NIC_FILTER_PROMISC ? "promisc " : "",
           n->filter.flags & NIC_FILTER_ALLMULTI ? "allmulti " : "", n->filter.mcast_count);
    printf("  RX       %u packets, %u errors, %u oversize, %u ring full, %u overflows\n",
           n->stat[NIC_STAT_RX_PACKETS], n->stat[NIC_STAT_RX_ERRORS], n->stat[NIC_STAT_RX_OVERSIZE],
           n->stat[NIC_STAT_RX_RING_FULL], n->stat[NIC_STAT_RX_OVERFLOWS]);
    printf("  TX       %u packets, %u drops, %u timeouts, %u underruns\n",
           n->stat[NIC_STAT_TX_PACKETS], n->stat[NIC_STAT_TX_DROPS], n->stat[NIC_STAT_TX_TIMEOUTS],
           n->stat[NIC_STAT_TX_UNDERRUNS]);
    printf("  IRQ      %u, %u unhandled\n", n->stat[NIC_STAT_IRQ], n->stat[NIC_STAT_IRQ_OTHER]);
    printf("  MAC RX   %u bytes, %u bad FCS, %u misaligned, %u runts, %u oversize\n",
           n->stat[NIC_STAT_MAC_RX_BYTES], n->stat[NIC_STAT_MAC_RX_FCS],
           n->stat[NIC_STAT_MAC_RX_ALIGN], n->stat[NIC_STAT_MAC_RX_RUNT],
           n->stat[NIC_STAT_MAC_RX_OVERSIZE]);
    printf("  MAC TX   %u bytes\n", n->stat[NIC_STAT_MAC_TX_BYTES]);
}

/** @brief Wait up to @p secs seconds for any non-loopback interface to get an address. */
static int WaitForAddress(Handle netd, const char *secs)
{
    uint32_t left_ms = (uint32_t)strtoul(secs, NULL, 10) * 1000U;
    static const uint8_t k_zero[sizeof(Ipv4Addr)];
    for (;;) {
        NetIf nif;
        for (unsigned i = 0; GetNetInterface(netd, i, &nif) == ZUZU_OK; i = nif.index + 1) {
            if (!(nif.flags & NET_IF_F_LOOPBACK) && memcmp(&nif.ip, k_zero, sizeof(k_zero)) != 0)
                return 0;
        }
        if (left_ms < WAIT_STEP_MS)
            return 1;
        Sleep(WAIT_STEP_MS);
        left_ms -= WAIT_STEP_MS;
    }
}

int main(int argc, char **argv)
{
    const char *service = NET_SERVICE;
    if (argc >= 3 && !strcmp(argv[1], "-S")) {
        service = argv[2];
        argc -= 2;
        argv += 2;
    }
    Handle netd;
    Err rc = FindService(service, TIMEOUT_POLL, &netd);
    if (rc != ZUZU_OK) {
        printf("ifconfig: can't find %s: %s\n", service, StrToError(rc));
        return rc;
    }

    if (argc == 3 && !strcmp(argv[1], "wait"))
        return WaitForAddress(netd, argv[2]);

    NetIf nif;
    if (argc == 1) {
        for (unsigned i = 0; (rc = GetNetInterface(netd, i, &nif)) == ZUZU_OK; i = nif.index + 1)
            PrintNetif(&nif);
        if (rc != ERR_NOENT) {
            printf("ifconfig: netd call failed (%d)\n", rc);
            return rc;
        }
        return 0;
    }

    rc = FindNetInterface(netd, argv[1], &nif);
    if (rc == ZUZU_OK) {
        argc--;
        argv++;
    } else if (rc == ERR_NOENT && strcmp(argv[1], "promisc") && strcmp(argv[1], "allmulti") &&
               strcmp(argv[1], "mcast")) {
        printf("ifconfig: no interface named %s\n", argv[1]);
        return ERR_NOENT;
    } else {
        rc = GetNetInterface(netd, 0, &nif);
    }
    if (rc != ZUZU_OK) {
        printf("ifconfig: netd call failed (%d)\n", rc);
        return rc;
    }

    if (argc > 1) {
        const char *what = "the filter";
        if (!strcmp(argv[1], "dhcp")) {
            what = "dhcp";
            rc = SetFlag(netd, &nif, NET_IF_F_DHCP, argc, argv);
        } else if (!strcmp(argv[1], "forward")) {
            what = "forwarding";
            rc = SetFlag(netd, &nif, NET_IF_F_FORWARD, argc, argv);
        } else if (!strcmp(argv[1], "nat")) {
            what = "nat";
            rc = SetFlag(netd, &nif, NET_IF_F_NAT, argc, argv);
        } else if (!strcmp(argv[1], "0") || strchr(argv[1], '/')) {
            what = "the address";
            rc = SetAddress(netd, &nif, argc, argv);
        } else {
            rc = SetFilter(netd, &nif, argc, argv);
        }
        if (rc != ZUZU_OK) {
            printf("ifconfig: cannot set %s: %s\n", what, StrToError(rc));
            return rc;
        }
        rc = GetNetInterface(netd, nif.index, &nif);
        if (rc != ZUZU_OK)
            return rc;
    }
    PrintNetif(&nif);
    return 0;
}
