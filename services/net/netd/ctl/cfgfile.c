#include "base/globals.h"
#include "ctl/netcfg.h"
#include "ipv4/route.h"
#include <fs/fsd_client.h>
#include <stdio.h>
#include <string.h>
#include <util/log.h>
#include <zuzu/zuzu.h>

/** @brief How long to wait for fsd before using the defaults, in milliseconds. */
#define FSD_WAIT_MS 2000u
/** @brief Largest file accepted, in bytes. */
#define CFG_FILE_MAX 4096u
/** @brief Most words on one line. */
#define CFG_WORDS 8

static NetCfg g_cfg;

/** @brief Read @p path into @p buf and NUL-terminate it. */
static Err ReadConfigFile(const char *path, char *buf, uint32_t cap)
{
    FsdConn fsd = {0};
    TRY(ConnectFsWait(&fsd, FSD_SHM_MIN, FSD_WAIT_MS));

    uint32_t fd;
    Err rc = OpenFile(&fsd, path, FSD_MODE_READ, &fd);
    if (rc == ZUZU_OK) {
        uint32_t len = 0, got = 0;
        do {
            rc = ReadFile(&fsd, fd, buf + len, cap - len, &got);
            len += rc == ZUZU_OK ? got : 0;
        } while (rc == ZUZU_OK && got && len < cap);
        if (rc == ZUZU_OK && len == cap)
            rc = ERR_OVERFLOW;
        else
            buf[len] = '\0';
        CloseFile(&fsd, fd);
    }
    DisconnectFs(&fsd);
    return rc;
}

/** @brief Copy an interface name; false if it does not fit. */
static bool CopyName(char *dst, const char *name)
{
    size_t n = strlen(name);
    if (n == 0 || n >= NETIF_NAME_MAX)
        return false;
    memcpy(dst, name, n + 1);
    return true;
}

/** @brief Parse "if <name> dhcp|<a.b.c.d/n> [nat] [forward]"; returns what is wrong, or NULL. */
static const char *ParseIf(char **word, int words)
{
    NetCfgIf e = {0};
    if (words < 3 || !CopyName(e.name, word[1]))
        return "want: if <name> dhcp|<a.b.c.d/n> [nat] [forward]";
    if (!strcmp(word[2], "dhcp"))
        e.flags = NET_IF_F_DHCP;
    else if (!ParseIpv4Cidr(word[2], &e.ip, &e.prefix_len) || !e.ip)
        return "bad address";
    for (int i = 3; i < words; i++) {
        if (!strcmp(word[i], "nat"))
            e.flags |= NET_IF_F_NAT;
        else if (!strcmp(word[i], "forward"))
            e.flags |= NET_IF_F_FORWARD;
        else
            return "unknown option";
    }
    for (int i = 0; i < NETIF_MAX; i++) {
        if (!strcmp(g_cfg.ifs[i].name, e.name))
            return "interface already configured";
        if (!g_cfg.ifs[i].name[0]) {
            g_cfg.ifs[i] = e;
            return NULL;
        }
    }
    return "too many interfaces";
}

/** @brief Parse "route <net/n>|default [via <gw>] dev <name>"; returns what is wrong, or NULL. */
static const char *ParseRoute(char **word, int words)
{
    NetCfgRoute e = {0};
    if (words < 4 || words % 2)
        return "want: route <a.b.c.d/n>|default [via <a.b.c.d>] dev <name>";
    if (strcmp(word[1], "default") && !ParseIpv4Cidr(word[1], &e.dst, &e.prefix_len))
        return "bad network";
    for (int i = 2; i < words; i += 2) {
        if (!strcmp(word[i], "via")) {
            if (!ParseIpv4(word[i + 1], &e.gateway))
                return "bad gateway";
        } else if (!strcmp(word[i], "dev")) {
            if (!CopyName(e.dev, word[i + 1]))
                return "bad interface name";
        } else {
            return "unknown option";
        }
    }
    if (!e.dev[0])
        return "missing dev <name>";
    for (int i = 0; i < NETCFG_ROUTES; i++) {
        if (!g_cfg.routes[i].dev[0]) {
            g_cfg.routes[i] = e;
            return NULL;
        }
    }
    return "too many routes";
}

/** @brief Split @p line into words in place; returns how many, or -1 if there are too many. */
static int Split(char *line, char **word)
{
    int n = 0;
    for (char *p = line; *p;) {
        while (*p == ' ' || *p == '\t' || *p == '\r')
            *p++ = '\0';
        if (!*p || *p == '#') {
            *p = '\0';
            break;
        }
        if (n == CFG_WORDS)
            return -1;
        word[n++] = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '#')
            p++;
    }
    return n;
}

/** @brief Fill g_cfg from @p text, logging and skipping bad lines. */
static void Parse(const char *path, char *text)
{
    unsigned line = 0;
    for (char *next; text; text = next) {
        next = strchr(text, '\n');
        if (next)
            *next++ = '\0';
        line++;

        char *word[CFG_WORDS];
        int words = Split(text, word);
        const char *bad = NULL;
        if (words == 0)
            continue;
        if (words < 0)
            bad = "too many words";
        else if (!strcmp(word[0], "if"))
            bad = ParseIf(word, words);
        else if (!strcmp(word[0], "route"))
            bad = ParseRoute(word, words);
        else
            bad = "unknown setting";
        if (bad)
            LOG_WARN(LOG_TAG, "%s:%u skipped: %s", path, line, bad);
    }
}

void NetCfgLoad(const char *service)
{
    static char text[CFG_FILE_MAX + 1];
    char path[48];
    const char *base = strrchr(service, '/');
    snprintf(path, sizeof(path), "/system/net/%s.cfg", base ? base + 1 : service);

    Err rc = ReadConfigFile(path, text, sizeof(text));
    if (rc == ZUZU_OK) {
        Parse(path, text);
        LOG_INFO(LOG_TAG, "config from %s", path);
        return;
    }
    bool defaults = !strcmp(service, NET_SERVICE);
    if (defaults)
        g_cfg = netcfg_default;
    LOG_INFO(LOG_TAG, "no %s (%s), %s", path, StrToError(rc),
             defaults ? "using the defaults" : "nothing configured");
}

const NetCfgIf *NetCfgFor(const char *name)
{
    for (int i = 0; i < NETIF_MAX; i++)
        if (g_cfg.ifs[i].name[0] && !strcmp(g_cfg.ifs[i].name, name))
            return &g_cfg.ifs[i];
    return NULL;
}

void NetCfgAddRoutes(NetInterface *nif)
{
    for (int i = 0; i < NETCFG_ROUTES; i++) {
        const NetCfgRoute *r = &g_cfg.routes[i];
        if (!r->dev[0] || strcmp(r->dev, nif->name))
            continue;
        if (r->gateway && nif->ip && !NetifOnLink(nif, r->gateway))
            LOG_WARN(LOG_TAG, "%s: gateway %u.%u.%u.%u is not on its subnet, route skipped",
                     nif->name, IP4(r->gateway));
        else if (!RouteAdd(r->dst, (uint8_t)r->prefix_len, r->gateway, nif, 0, ROUTE_STATIC))
            LOG_WARN(LOG_TAG, "%s: route table full", nif->name);
    }
}
