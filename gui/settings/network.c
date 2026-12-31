#include "settings.h"

#include <net/config.h>
#include <string.h>
#include <zuzu/zuzu.h>

static Handle g_netd = HANDLE_NONE;
static uint32_t g_index;
static lv_obj_t *g_auto;
static lv_obj_t *g_address;
static lv_obj_t *g_gateway;
static lv_obj_t *g_apply;
static lv_obj_t *g_status;

static uint32_t PrefixLength(uint32_t bits) { return (uint32_t)__builtin_popcount(bits); }

/** @brief Finds the first interface that is not loopback. */
static Err GetInterface(NetIf *nif)
{
    if (g_netd < 0)
        TRY(FindService(NET_SERVICE, TIMEOUT_POLL, &g_netd));
    for (uint32_t i = 0;; i = nif->index + 1) {
        Err rc = GetNetInterface(g_netd, i, nif);
        if (rc == ERR_DEAD)
            CloseHandle(&g_netd);
        if (rc != ZUZU_OK)
            return rc;
        if (!(nif->flags & NET_IF_F_LOOPBACK))
            return ZUZU_OK;
    }
}

static void EnableFields(void)
{
    bool on = lv_obj_has_state(g_auto, LV_STATE_CHECKED);
    lv_obj_set_state(g_address, LV_STATE_DISABLED, on);
    lv_obj_set_state(g_gateway, LV_STATE_DISABLED, on);
}

static void Fill(void)
{
    NetIf nif;
    Err rc = GetInterface(&nif);
    lv_obj_set_state(g_apply, LV_STATE_DISABLED, rc != ZUZU_OK);
    if (rc != ZUZU_OK) {
        lv_label_set_text(g_status, "No network adapter was found.");
        return;
    }
    g_index = nif.index;
    lv_obj_set_state(g_auto, LV_STATE_CHECKED, (nif.flags & NET_IF_F_DHCP) != 0);
    char ip[20];
    FormatIpv4(nif.ip, ip);
    char text[24];
    lv_snprintf(text, sizeof(text), "%s/%u", ip, (unsigned)PrefixLength(nif.netmask));
    lv_textarea_set_text(g_address, text);
    FormatIpv4(nif.gateway, ip);
    lv_textarea_set_text(g_gateway, nif.gateway ? ip : "");
    EnableFields();
}

static void AutoChanged(lv_event_t *e)
{
    (void)e;
    EnableFields();
}

static void Apply(lv_event_t *e)
{
    (void)e;
    Err rc;
    if (lv_obj_has_state(g_auto, LV_STATE_CHECKED)) {
        rc = SetNetInterfaceFlags(g_netd, g_index, NET_IF_F_DHCP, 0);
    } else {
        Ipv4Addr ip;
        Ipv4Addr gateway = 0;
        uint32_t prefix;
        const char *gw = lv_textarea_get_text(g_gateway);
        if (!ParseIpv4Cidr(lv_textarea_get_text(g_address), &ip, &prefix)) {
            lv_label_set_text(g_status, "Write the address like 192.168.1.20/24.");
            return;
        }
        if (gw[0] && !ParseIpv4(gw, &gateway)) {
            lv_label_set_text(g_status, "Write the gateway like 192.168.1.1, or leave it empty.");
            return;
        }
        rc = SetNetInterfaceFlags(g_netd, g_index, 0, NET_IF_F_DHCP);
        if (rc == ZUZU_OK)
            rc = SetNetInterfaceAddr(g_netd, g_index, ip, prefix, gateway);
    }
    if (rc == ZUZU_OK)
        lv_label_set_text(g_status, "Done.");
    else
        lv_label_set_text_fmt(g_status, "Could not change it: %s", StrToError(rc));
}

static lv_obj_t *Field(lv_obj_t *parent, const char *name)
{
    lv_label_set_text(lv_label_create(parent), name);
    lv_obj_t *field = lv_textarea_create(parent);
    lv_textarea_set_one_line(field, true);
    lv_textarea_set_max_length(field, 18);
    lv_textarea_set_accepted_chars(field, "0123456789./");
    lv_obj_set_width(field, 220);
    return field;
}

void BuildNetwork(lv_obj_t *page)
{
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(page, 10, 0);
    lv_obj_t *group = CreateZzGroup(page, "Address");
    lv_obj_set_width(group, LV_PCT(100));
    g_auto = lv_checkbox_create(group);
    lv_checkbox_set_text(g_auto, "Get an address automatically");
    lv_obj_add_event_cb(g_auto, AutoChanged, LV_EVENT_VALUE_CHANGED, NULL);
    g_address = Field(group, "Address and prefix");
    g_gateway = Field(group, "Gateway");
    g_apply = lv_button_create(group);
    lv_label_set_text(lv_label_create(g_apply), "Apply");
    lv_obj_add_event_cb(g_apply, Apply, LV_EVENT_CLICKED, NULL);
    g_status = lv_label_create(page);
    AddZzStyle(g_status, ZZ_STYLE_DIM);
    lv_obj_set_width(g_status, LV_PCT(100));
    lv_label_set_text(g_status, "Changes last until the next restart.");
    Fill();
}
