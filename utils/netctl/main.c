#include <net/config.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define USAGE                                                                                      \
    "usage: netctl [-S netd-service] route [add a.b.c.d/n|default [via a.b.c.d] dev ifname\n"      \
    "                                      [metric n] | del a.b.c.d/n|default]\n"                  \
    "       netctl [-S netd-service] nat\n"

/** @brief Interface names by slot; lo sits at the slot after the last real one. */
static char if_names[8][8];

/** @brief Fill if_names from netd's interface walk. */
static Err LoadNames(Handle netd)
{
    NetIf nif;
    Err rc;
    for (uint32_t i = 0; (rc = GetNetInterface(netd, i, &nif)) == ZUZU_OK; i = nif.index + 1) {
        if (nif.index < sizeof(if_names) / sizeof(if_names[0]))
            memcpy(if_names[nif.index], nif.name, sizeof(if_names[0]) - 1);
    }
    return rc == ERR_NOENT ? ZUZU_OK : rc;
}

/** @brief Slot of the interface named @p name, or -1. */
static int IfIndex(const char *name)
{
    for (unsigned i = 0; i < sizeof(if_names) / sizeof(if_names[0]); i++)
        if (if_names[i][0] && !strncmp(if_names[i], name, sizeof(if_names[0])))
            return (int)i;
    return -1;
}

/** @brief Parse "a.b.c.d/n" or "default" into @p dst and @p prefix_len. */
static bool ParseDst(const char *s, Ipv4Addr *dst, uint32_t *prefix_len)
{
    if (!strcmp(s, "default")) {
        *dst = 0;
        *prefix_len = 0;
        return true;
    }
    return ParseIpv4Cidr(s, dst, prefix_len);
}

/** @brief Print the route table in lookup order. */
static Err ListRoutes(Handle netd)
{
    static const char *const origins[] = {"connected", "dhcp", "static", "loopback"};
    NetRoute r;
    Err rc;
    for (uint32_t i = 0; (rc = GetNetRoute(netd, i, &r)) == ZUZU_OK; i++) {
        if (r.prefix_len == 0)
            printf("default");
        else
            printf("%u.%u.%u.%u/%u", IP4(r.dst), r.prefix_len);
        if (r.gateway)
            printf(" via %u.%u.%u.%u", IP4(r.gateway));
        const char *dev =
            r.ifindex < sizeof(if_names) / sizeof(if_names[0]) && if_names[r.ifindex][0]
                ? if_names[r.ifindex]
                : "?";
        printf(" dev %s proto %s metric %u\n", dev,
               r.origin < sizeof(origins) / sizeof(origins[0]) ? origins[r.origin] : "?", r.metric);
    }
    return rc == ERR_NOENT ? ZUZU_OK : rc;
}

/** @brief Print the NAT counters, then one line per session. */
static Err ListNat(Handle netd)
{
    static const char *const states[] = {"new", "established", "closing"};
    NetNatStats st;
    Err rc = GetNatStats(netd, &st);
    if (rc != ZUZU_OK)
        return rc;
    printf("out %u  in %u  filtered %u  no_port %u  full %u\n", st.out, st.in, st.filtered,
           st.no_port, st.full);
    printf("sessions %u  mappings %u\n", st.sessions, st.mappings);

    NetNatEntry e;
    for (uint32_t i = 0; (rc = GetNatEntry(netd, i, &e)) == ZUZU_OK; i = e.index + 1) {
        const char *proto = e.proto == 1    ? "icmp"
                            : e.proto == 6  ? "tcp"
                            : e.proto == 17 ? "udp"
                                            : "?";
        printf("%-4s %u.%u.%u.%u:%u ext %u -> %u.%u.%u.%u", proto, IP4(e.lan_ip), e.lan_port,
               e.ext_port, IP4(e.rem_ip));
        if (e.proto != 1)
            printf(":%u", e.rem_port);
        printf(" %s%s %us\n", e.state < 3 ? states[e.state] : "?",
               e.origin == NET_NAT_RULE ? " rule" : "", (e.expires_ms + 999) / 1000);
    }
    return rc == ERR_NOENT ? ZUZU_OK : rc;
}

/** @brief Handle "route add ..." and "route del ..."; argv[0] is "add" or "del". */
static Err ChangeRoute(Handle netd, int argc, char **argv)
{
    bool add = !strcmp(argv[0], "add");
    if ((!add && strcmp(argv[0], "del")) || argc < 2) {
        printf(USAGE);
        return ERR_BADARG;
    }
    NetRoute route = {0};
    if (!ParseDst(argv[1], &route.dst, &route.prefix_len)) {
        printf("netctl: bad destination %s\n", argv[1]);
        return ERR_BADARG;
    }
    if (!add && argc != 2) {
        printf(USAGE);
        return ERR_BADARG;
    }

    int ifindex = -1;
    for (int i = 2; add && i < argc; i += 2) {
        if (i + 1 >= argc) {
            printf(USAGE);
            return ERR_BADARG;
        }
        if (!strcmp(argv[i], "via")) {
            if (!ParseIpv4(argv[i + 1], &route.gateway)) {
                printf("netctl: bad gateway %s\n", argv[i + 1]);
                return ERR_BADARG;
            }
        } else if (!strcmp(argv[i], "dev")) {
            if ((ifindex = IfIndex(argv[i + 1])) < 0) {
                printf("netctl: no interface named %s\n", argv[i + 1]);
                return ERR_NOENT;
            }
        } else if (!strcmp(argv[i], "metric")) {
            char *end;
            route.metric = (uint32_t)strtoul(argv[i + 1], &end, 10);
            if (*end) {
                printf("netctl: bad metric %s\n", argv[i + 1]);
                return ERR_BADARG;
            }
        } else {
            printf(USAGE);
            return ERR_BADARG;
        }
    }
    if (add && ifindex < 0) {
        printf(USAGE);
        return ERR_BADARG;
    }
    route.ifindex = (uint32_t)ifindex;

    Err rc = add ? AddNetRoute(netd, &route) : DeleteNetRoute(netd, route.dst, route.prefix_len);
    if (rc != ZUZU_OK)
        printf("netctl: cannot %s route: %s\n", argv[0], StrToError(rc));
    return rc;
}

int main(int argc, char **argv)
{
    const char *service = NET_SERVICE;
    if (argc >= 3 && !strcmp(argv[1], "-S")) {
        service = argv[2];
        argc -= 2;
        argv += 2;
    }
    bool nat = argc == 2 && !strcmp(argv[1], "nat");
    if (!nat && (argc < 2 || strcmp(argv[1], "route"))) {
        printf(USAGE);
        return ERR_BADARG;
    }
    Handle netd;
    Err rc = FindService(service, TIMEOUT_POLL, &netd);
    if (rc != ZUZU_OK) {
        printf("netctl: can't find %s: %s\n", service, StrToError(rc));
        return rc;
    }
    if (nat) {
        rc = ListNat(netd);
        if (rc != ZUZU_OK)
            printf("netctl: netd call failed: %s\n", StrToError(rc));
        return rc;
    }
    rc = LoadNames(netd);
    if (rc == ZUZU_OK && argc > 2)
        return ChangeRoute(netd, argc - 2, argv + 2);
    if (rc == ZUZU_OK)
        rc = ListRoutes(netd);
    if (rc != ZUZU_OK)
        printf("netctl: netd call failed: %s\n", StrToError(rc));
    return rc;
}
