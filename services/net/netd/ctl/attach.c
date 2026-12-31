#include "ctl/attach.h"
#include "base/globals.h"
#include "ctl/netcfg.h"
#include "ipv4/arp.h"
#include "ipv4/dhcp.h"
#include "ipv4/route.h"
#include "netif/netif.h"
#include <msg/session.h>
#include <proto/name.h>
#include <proto/nic.h>
#include <stdio.h>
#include <string.h>
#include <util/log.h>

/** @brief An address given on the command line as ifname=a.b.c.d/n. */
typedef struct {
    char name[NETIF_NAME_MAX]; /**< Interface it applies to. */
    Ipv4Addr ip;               /**< Address. */
    Ipv4Addr netmask;          /**< Mask built from the prefix length. */
} StaticAddr;

static StaticAddr g_static[NETIF_MAX];
static int g_static_count;

/** @brief Parse "ifname=a.b.c.d/n" into the next g_static entry; false if malformed. */
bool AttachParseStatic(const char *arg)
{
    const char *eq = strchr(arg, '=');
    if (!eq || eq == arg || (size_t)(eq - arg) >= NETIF_NAME_MAX || g_static_count >= NETIF_MAX)
        return false;

    StaticAddr *s = &g_static[g_static_count];
    memset(s, 0, sizeof(*s));
    uint32_t prefix;
    if (!ParseIpv4Cidr(eq + 1, &s->ip, &prefix))
        return false;
    memcpy(s->name, arg, (size_t)(eq - arg));
    s->netmask = GetIpv4PrefixMask(prefix);
    g_static_count++;
    return true;
}

/** @brief The command-line address for interface @p name, or NULL. */
static const StaticAddr *StaticAddrFor(const char *name)
{
    for (int i = 0; i < g_static_count; i++)
        if (!strncmp(g_static[i].name, name, NETIF_NAME_MAX))
            return &g_static[i];
    return NULL;
}

/** @brief Give a new interface its address, flags and routes; the command line's address wins. */
static void ConfigureNew(NetInterface *nif)
{
    const StaticAddr *s = StaticAddrFor(nif->name);
    const NetCfgIf *cfg = NetCfgFor(nif->name);

    if (cfg)
        nif->flags |= cfg->flags & (NET_IF_F_FORWARD | NET_IF_F_NAT);
    if (s) {
        nif->ip = s->ip;
        nif->netmask = s->netmask;
    } else if (cfg && !(cfg->flags & NET_IF_F_DHCP)) {
        nif->ip = cfg->ip;
        nif->netmask = GetIpv4PrefixMask(cfg->prefix_len);
    }

    if (nif->ip) {
        RouteSetConnected(nif);
        LOG_INFO(LOG_TAG, "%s: static %u.%u.%u.%u mask %u.%u.%u.%u", nif->name, IP4(nif->ip),
                 IP4(nif->netmask));
    } else {
        DhcpStart(nif);
    }
    NetCfgAddRoutes(nif);
}

/** @brief Which driver owns each netifs[] slot, by index. */
static struct {
    uint64_t key;  /**< Tells the hardware apart. */
    uint32_t type; /**< A NicType. */
    uint32_t unit; /**< The N in eth<N>. */
} g_owner[NETIF_MAX];

/** @brief State of a driver's session. */
typedef struct {
    NetInterface *nif; /**< Its interface. */
} DriverState;

/** @brief Lowest unit number no interface of @p type has. */
static uint32_t FreeUnit(uint32_t type)
{
    for (uint32_t unit = 0;; unit++) {
        bool taken = false;
        for (int i = 0; i < NETIF_MAX; i++)
            taken |= netifs[i].known && g_owner[i].type == type && g_owner[i].unit == unit;
        if (!taken)
            return unit;
    }
}

/** @brief The interface that belonged to @p key before, else a free slot, else NULL. */
static NetInterface *SlotFor(uint64_t key)
{
    NetInterface *spare = NULL;
    for (int i = NETIF_MAX - 1; i >= 0; i--) {
        if (netifs[i].known && g_owner[i].key == key)
            return &netifs[i];
        if (!netifs[i].known)
            spare = &netifs[i];
    }
    return spare;
}

/** @brief SESSION_START: gives the driver its interface, the same one as before if it restarted. */
static Err OnDriver(Request *r, const void *msg)
{
    static const char *const prefix[NIC_TYPE_COUNT] = {"eth", "wlan", "pwire"};
    const NicStartRequest *req = msg;
    Session *s = r->session;
    if (req->type >= NIC_TYPE_COUNT || s->bell < 0)
        return ERR_BADARG;
    uint64_t key = req->key;
    for (int i = 0; req->key == 0 && i < NIC_MAC_LEN; i++)
        key = (key << 8) | req->mac[i];

    NetInterface *nif = SlotFor(key);
    if (!nif)
        return ERR_NOMEM;
    bool again = nif->known;
    if (!again) {
        uint32_t unit = FreeUnit(req->type);
        g_owner[nif->index].key = key;
        g_owner[nif->index].type = req->type;
        g_owner[nif->index].unit = unit;
        snprintf(nif->name, sizeof(nif->name), "%s%u", prefix[req->type], (unsigned)unit);
    }

    NicShm *shm = s->shm.ptr;
    shm->stats.link_down = req->link_down;
    NicStartReply rep = {.status = ZUZU_OK};
    memcpy(rep.name, nif->name, sizeof(rep.name));
    TRY(ReplyMessage(r, &rep, sizeof(rep)));

    if (nif->drv.session)
        EndSession(nif->drv.session);
    ((DriverState *)s->state)->nif = nif;
    memcpy(nif->mac, req->mac, sizeof(nif->mac));
    NetifSetDriver(nif, s);
    nif->link_up = !req->link_down;
    LOG_INFO(LOG_TAG, "%s: driver %s", nif->name, again ? "reattached" : "attached");
    if (again) {
        NetifSendFilter(nif);
        ArpFlush(nif);
        DhcpLinkUp(nif);
    } else {
        ConfigureNew(nif);
    }
    return ZUZU_OK;
}

/** @brief A driver went away; its interface stays, without a link. */
static void OnDriverGone(Session *s)
{
    NetInterface *nif = ((DriverState *)s->state)->nif;
    if (nif->drv.session != s)
        return;
    LOG_WARN(LOG_TAG, "%s: driver gone", nif->name);
    NetifDropDriver(nif);
}

Err AttachStart(Loop *loop, const char *service)
{
    static Server server;
    static const SessionClass drivers = {
        .state_size = sizeof(DriverState),
        .max = NETIF_MAX + 1,
        .shm_min = NIC_SHM_BYTES,
        .shm_max = NIC_SHM_BYTES,
        .start_min_len = sizeof(NicStartRequest),
        .on_start = OnDriver,
        .on_close = OnDriverGone,
    };
    char name[NAME_MAX_LEN];
    int len = snprintf(name, sizeof(name), "%s" NIC_SERVICE_SUFFIX, service);
    if (len < 0 || (size_t)len >= sizeof(name))
        return ERR_OVERFLOW;
    return StartServer(&server, loop, &(ServerSpec){.name = name, .sessions = &drivers});
}
