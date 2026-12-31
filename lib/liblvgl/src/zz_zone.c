/**
 * @file
 * @brief The time zone picker: a region, then a place in it.
 */

#include <fs/fsd_client.h>
#include <string.h>
#include <time/time.h>
#include <util/tz.h>
#include <zgfx/zz_theme.h>
#include <zgfx/zz_widgets.h>
#include <zuzu/zuzu.h>

#define ZONES_PATH "/system/time/zones"
#define SETTING_PATH "/settings/timezone"
#define ZONES_MAX (64U * 1024U)
#define OPTIONS_MAX 6144

static const char *const k_regions[] = {"Africa", "America",   "Antarctica", "Asia",   "Atlantic",
                                        "Australia", "Europe", "Indian",     "Pacific", "Etc"};
#define REGIONS (sizeof(k_regions) / sizeof(k_regions[0]))

/** @brief The zone file, "<name> <rule>" per line, ending in a NUL; NULL until it is read. */
static char *g_zones;
static lv_obj_t *g_region;
static lv_obj_t *g_place;
static lv_obj_t *g_offset;

static Err ReadZones(void)
{
    if (g_zones)
        return ZUZU_OK;
    FsdConn fsd = {0};
    TRY(ConnectFs(&fsd, FSD_SHM_DEFAULT));
    FsdStat st;
    uint32_t fd;
    char *text = NULL;
    uint32_t len = 0;
    Err rc = GetFileStat(&fsd, ZONES_PATH, &st);
    if (rc == ZUZU_OK && st.size > ZONES_MAX)
        rc = ERR_MALFORMED;
    if (rc == ZUZU_OK)
        rc = OpenFile(&fsd, ZONES_PATH, FSD_MODE_READ, &fd);
    if (rc == ZUZU_OK) {
        text = lv_malloc(st.size + 1U);
        rc = text ? ZUZU_OK : ERR_NOMEM;
        uint32_t got = 1;
        while (rc == ZUZU_OK && len < st.size && got > 0) {
            rc = ReadFile(&fsd, fd, text + len, st.size - len, &got);
            len += rc == ZUZU_OK ? got : 0;
        }
        CloseFile(&fsd, fd);
    }
    DisconnectFs(&fsd);
    if (rc != ZUZU_OK) {
        lv_free(text);
        return rc;
    }
    text[len] = '\0';
    g_zones = text;
    return ZUZU_OK;
}

static Err SaveZone(const char *name)
{
    FsdConn fsd = {0};
    TRY(ConnectFs(&fsd, FSD_SHM_DEFAULT));
    uint32_t fd;
    Err rc = OpenFile(&fsd, SETTING_PATH, FSD_MODE_WRITE | FSD_MODE_CREATE_ALWAYS, &fd);
    if (rc == ZUZU_OK) {
        uint32_t put = 0;
        uint32_t len = (uint32_t)strlen(name);
        rc = WriteFile(&fsd, fd, name, len, &put);
        Err closed = CloseFile(&fsd, fd);
        if (rc == ZUZU_OK)
            rc = put == len ? closed : ERR_IO;
    }
    DisconnectFs(&fsd);
    return rc;
}

static void ShowOffset(void)
{
    TimeZone zone;
    TzRule rule;
    int64_t us;
    if (!ReadTimeZone(&zone) || !ParseTzRule(zone.rule, &rule)) {
        lv_label_set_text(g_offset, "The time service is not running.");
        return;
    }
    int32_t off = ReadTime(&us) ? GetTzOffset(&rule, us / 1000000, NULL) : rule.std_offset;
    int32_t mins = LV_ABS(off) / 60;
    lv_label_set_text_fmt(g_offset, "UTC%c%02d:%02d%s", off < 0 ? '-' : '+', (int)(mins / 60),
                          (int)(mins % 60), rule.has_dst ? ", with daylight saving" : "");
}

/** @brief Lists the places of a region; selects the one called @p place, if given. */
static void ListPlaces(uint32_t region, const char *place)
{
    static char options[OPTIONS_MAX];
    size_t used = 0;
    uint32_t count = 0;
    uint32_t selected = 0;
    size_t skip = strlen(k_regions[region]);
    for (const char *line = g_zones; line && *line;) {
        const char *end = strchr(line, '\n');
        const char *space = strchr(line, ' ');
        if (space && (!end || space < end) && strncmp(line, k_regions[region], skip) == 0 &&
            line[skip] == '/') {
            const char *name = line + skip + 1;
            size_t len = (size_t)(space - name);
            if (used + len + 2 > sizeof(options))
                break;
            if (used)
                options[used++] = '\n';
            memcpy(options + used, name, len);
            if (place && strlen(place) == len && strncmp(name, place, len) == 0)
                selected = count;
            used += len;
            count++;
        }
        line = end ? end + 1 : NULL;
    }
    options[used] = '\0';
    lv_dropdown_set_options(g_place, options);
    lv_dropdown_set_selected(g_place, selected);
}

static bool FindRule(const char *name, char rule[TIME_ZONE_RULE_MAX])
{
    size_t skip = strlen(name);
    for (const char *line = g_zones; line && *line;) {
        const char *end = strchr(line, '\n');
        if (strncmp(line, name, skip) == 0 && line[skip] == ' ') {
            size_t len = end ? (size_t)(end - line) - skip - 1 : strlen(line + skip + 1);
            if (len >= TIME_ZONE_RULE_MAX)
                return false;
            memcpy(rule, line + skip + 1, len);
            rule[len] = '\0';
            return true;
        }
        line = end ? end + 1 : NULL;
    }
    return false;
}

static void UsePlace(void)
{
    TimeZone zone = {0};
    char place[TIME_ZONE_NAME_MAX];
    lv_dropdown_get_selected_str(g_place, place, sizeof(place));
    lv_snprintf(zone.name, sizeof(zone.name), "%s/%s", k_regions[lv_dropdown_get_selected(g_region)],
                place);
    Err rc = FindRule(zone.name, zone.rule) ? SetTimeZone(&zone) : ERR_NOENT;
    if (rc == ZUZU_OK)
        rc = SaveZone(zone.name);
    if (rc == ZUZU_OK)
        ShowOffset();
    else
        lv_label_set_text_fmt(g_offset, "Could not use and save it: %s", StrToError(rc));
}

static void RegionPicked(lv_event_t *e)
{
    (void)e;
    ListPlaces(lv_dropdown_get_selected(g_region), NULL);
    UsePlace();
}

static void PlacePicked(lv_event_t *e)
{
    (void)e;
    UsePlace();
}

lv_obj_t *CreateZzZonePicker(lv_obj_t *parent)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_gap(row, 8, 0);
    g_region = lv_dropdown_create(row);
    lv_obj_set_width(g_region, 120);
    lv_dropdown_clear_options(g_region);
    for (uint32_t i = 0; i < REGIONS; i++)
        lv_dropdown_add_option(g_region, k_regions[i], LV_DROPDOWN_POS_LAST);
    g_place = lv_dropdown_create(row);
    lv_obj_set_width(g_place, 220);
    g_offset = lv_label_create(row);
    lv_obj_set_width(g_offset, LV_PCT(100));
    AddZzStyle(g_offset, ZZ_STYLE_DIM);

    if (ReadZones() != ZUZU_OK) {
        lv_dropdown_set_options(g_place, "");
        lv_label_set_text(g_offset, "The list of time zones could not be read.");
        lv_obj_set_state(g_region, LV_STATE_DISABLED, true);
        lv_obj_set_state(g_place, LV_STATE_DISABLED, true);
        return row;
    }
    TimeZone zone;
    uint32_t region = REGIONS - 1;
    const char *place = "UTC";
    if (ReadTimeZone(&zone)) {
        for (uint32_t i = 0; i < REGIONS; i++) {
            size_t n = strlen(k_regions[i]);
            if (strncmp(zone.name, k_regions[i], n) == 0 && zone.name[n] == '/') {
                region = i;
                place = zone.name + n + 1;
            }
        }
    }
    lv_dropdown_set_selected(g_region, region);
    ListPlaces(region, place);
    ShowOffset();
    lv_obj_add_event_cb(g_region, RegionPicked, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(g_place, PlacePicked, LV_EVENT_VALUE_CHANGED, NULL);
    return row;
}
