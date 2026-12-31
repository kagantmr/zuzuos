#include "diag.h"

#include <fs/fsd_client.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

#define SPACE_MS 5000
#define SCAN_MS 10
#define SCAN_BATCH 32
#define MAX_DEPTH 8
#define MAX_FOLDERS 32
#define SPEED_FILE "/bin/netsurf"
#define SPEED_BYTES (4U * 1024U * 1024U)

typedef struct {
    char name[FSD_NAME_MAX];
    uint64_t bytes;
    uint32_t files;
} Folder;

/** @brief A directory being read: how long its path is, and the next entry. */
typedef struct {
    size_t len;
    uint32_t next;
} Level;

static FsdConn g_fsd;
static bool g_up;
static lv_obj_t *g_bar;
static lv_obj_t *g_used;
static lv_obj_t *g_free;
static lv_obj_t *g_total;
static lv_obj_t *g_cluster;
static lv_obj_t *g_table;
static lv_obj_t *g_scan_status;
static lv_obj_t *g_rescan;
static lv_obj_t *g_speed;
static lv_obj_t *g_speed_button;

static Folder g_folders[MAX_FOLDERS];
static uint32_t g_nfolders;
static uint32_t g_folder;
static char g_path[FSD_PATH_MAX];
static Level g_levels[MAX_DEPTH];
static int g_depth;
static bool g_missed;
static lv_timer_t *g_scan;

static uint32_t g_speed_fd;
static uint32_t g_speed_done;
static uint64_t g_speed_us;
static lv_timer_t *g_speed_timer;

static void FormatBytes(uint64_t bytes, char *out, size_t size)
{
    static const char *const kUnits[] = {"KB", "MB", "GB", "TB"};
    uint64_t tenths = (bytes * 10U) / 1024U;
    size_t unit = 0;
    while (tenths >= 10240U && unit < 3) {
        tenths /= 1024U;
        unit++;
    }
    snprintf(out, size, "%u.%u %s", (unsigned)(tenths / 10U), (unsigned)(tenths % 10U),
             kUnits[unit]);
}

static void ShowBytes(lv_obj_t *label, uint64_t bytes)
{
    char text[24];
    FormatBytes(bytes, text, sizeof(text));
    lv_label_set_text(label, text);
}

static void ShowSpace(lv_timer_t *timer)
{
    (void)timer;
    FsdSpace s;
    if (!g_up || GetDiskSpace(&g_fsd, &s) != ZUZU_OK || s.total == 0) {
        lv_label_set_text(g_used, "not available");
        return;
    }
    lv_bar_set_value(g_bar, (int32_t)((s.total - s.free) * 100U / s.total), LV_ANIM_OFF);
    ShowBytes(g_used, s.total - s.free);
    ShowBytes(g_free, s.free);
    ShowBytes(g_total, s.total);
    lv_label_set_text_fmt(g_cluster, "%u bytes", (unsigned)s.block_size);
}

/* ---- folder sizes ---- */

static int BySize(const void *a, const void *b)
{
    const Folder *x = a;
    const Folder *y = b;
    return x->bytes < y->bytes ? 1 : x->bytes > y->bytes ? -1 : 0;
}

static void ShowFolders(void)
{
    lv_table_set_row_count(g_table, g_nfolders);
    for (uint32_t i = 0; i < g_nfolders; i++) {
        char text[24];
        FormatBytes(g_folders[i].bytes, text, sizeof(text));
        lv_table_set_cell_value(g_table, i, 0, g_folders[i].name);
        lv_table_set_cell_value(g_table, i, 1, text);
        lv_table_set_cell_value_fmt(g_table, i, 2, "%u", (unsigned)g_folders[i].files);
    }
}

static void Enter(const char *name)
{
    size_t len = g_depth ? g_levels[g_depth - 1].len : 0;
    int n = snprintf(g_path + len, sizeof(g_path) - len, "/%s", name);
    if (g_depth == MAX_DEPTH || n < 0 || (size_t)n >= sizeof(g_path) - len) {
        g_path[len] = '\0';
        g_missed = true;
        return;
    }
    g_levels[g_depth++] = (Level){.len = len + (size_t)n};
}

static void FinishScan(void)
{
    lv_timer_delete(g_scan);
    g_scan = NULL;
    qsort(g_folders, g_nfolders, sizeof(g_folders[0]), BySize);
    ShowFolders();
    lv_label_set_text(g_scan_status,
                      g_missed ? "Some folders could not be counted." : "Largest first, with how many files each holds.");
    lv_obj_remove_state(g_rescan, LV_STATE_DISABLED);
}

/** @brief Reads one batch of one directory, so the window stays usable. */
static void ScanStep(lv_timer_t *timer)
{
    (void)timer;
    static FsdDirEntry batch[SCAN_BATCH];
    if (g_depth == 0) {
        if (g_folder == g_nfolders) {
            FinishScan();
            return;
        }
        Enter(g_folders[g_folder].name);
        return;
    }
    Level *l = &g_levels[g_depth - 1];
    g_path[l->len] = '\0';
    uint32_t got = 0;
    if (ReadDirectory(&g_fsd, g_path, l->next, batch, SCAN_BATCH, &got) != ZUZU_OK)
        g_missed = true;
    for (uint32_t i = 0; i < got; i++) {
        l->next++;
        if (batch[i].type == FSD_TYPE_DIR) {
            if (strcmp(batch[i].name, ".") == 0 || strcmp(batch[i].name, "..") == 0)
                continue;
            Enter(batch[i].name);
            return;
        }
        g_folders[g_folder].bytes += batch[i].size;
        g_folders[g_folder].files++;
    }
    if (got > 0)
        return;
    if (--g_depth == 0) {
        g_folder++;
        ShowFolders();
    }
}

static void StartScan(void)
{
    static FsdDirEntry batch[SCAN_BATCH];
    if (!g_up || g_scan)
        return;
    memset(g_folders, 0, sizeof(g_folders));
    g_nfolders = 0;
    g_folder = 0;
    g_depth = 0;
    g_missed = false;
    uint32_t next = 0;
    uint32_t got = 0;
    while (ReadDirectory(&g_fsd, "/", next, batch, SCAN_BATCH, &got) == ZUZU_OK && got > 0) {
        next += got;
        for (uint32_t i = 0; i < got; i++) {
            if (batch[i].type != FSD_TYPE_DIR)
                continue;
            if (g_nfolders == MAX_FOLDERS)
                g_missed = true;
            else
                strcpy(g_folders[g_nfolders++].name, batch[i].name);
        }
    }
    ShowFolders();
    lv_label_set_text(g_scan_status, "Counting...");
    lv_obj_add_state(g_rescan, LV_STATE_DISABLED);
    g_scan = lv_timer_create(ScanStep, SCAN_MS, NULL);
}

static void Rescan(lv_event_t *e)
{
    (void)e;
    StartScan();
}

/* ---- read speed ---- */

static void SpeedStep(lv_timer_t *timer)
{
    uint32_t got = 0;
    uint64_t start = GetUptimeUs();
    Err rc = ReadFile(&g_fsd, g_speed_fd, NULL, FSD_SHM_DEFAULT, &got);
    g_speed_us += GetUptimeUs() - start;
    g_speed_done += got;
    if (rc == ZUZU_OK && got > 0 && g_speed_done < SPEED_BYTES)
        return;
    CloseFile(&g_fsd, g_speed_fd);
    lv_timer_delete(timer);
    g_speed_timer = NULL;
    lv_obj_remove_state(g_speed_button, LV_STATE_DISABLED);
    if (rc != ZUZU_OK || g_speed_us == 0) {
        lv_label_set_text(g_speed, "The test failed.");
        return;
    }
    char text[24];
    FormatBytes((uint64_t)g_speed_done * 1000000U / g_speed_us, text, sizeof(text));
    lv_label_set_text_fmt(g_speed, "%s per second", text);
}

static void TestSpeed(lv_event_t *e)
{
    (void)e;
    if (!g_up || g_speed_timer)
        return;
    if (OpenFile(&g_fsd, SPEED_FILE, FSD_MODE_READ, &g_speed_fd) != ZUZU_OK) {
        lv_label_set_text(g_speed, "Needs " SPEED_FILE);
        return;
    }
    g_speed_done = 0;
    g_speed_us = 0;
    lv_label_set_text(g_speed, "Reading...");
    lv_obj_add_state(g_speed_button, LV_STATE_DISABLED);
    g_speed_timer = lv_timer_create(SpeedStep, 1, NULL);
}

static lv_obj_t *Button(lv_obj_t *parent, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_label_set_text(lv_label_create(btn), text);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    return btn;
}

void BuildDisk(lv_obj_t *page)
{
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(page, 12, 0);

    lv_obj_t *left = lv_obj_create(page);
    lv_obj_remove_style_all(left);
    lv_obj_set_size(left, 330, LV_PCT(100));
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(left, 12, 0);

    lv_obj_t *space = CreateZzGroup(left, "SD card");
    lv_obj_set_width(space, LV_PCT(100));
    g_bar = lv_bar_create(space);
    lv_obj_set_size(g_bar, LV_PCT(100), 18);
    lv_obj_set_style_radius(g_bar, 0, 0);
    lv_obj_set_style_radius(g_bar, 0, LV_PART_INDICATOR);
    AddZzSunken(g_bar);
    g_used = CreateZzKeyValue(space, "Used");
    g_free = CreateZzKeyValue(space, "Free");
    g_total = CreateZzKeyValue(space, "Total");
    g_cluster = CreateZzKeyValue(space, "Smallest piece a file takes");

    lv_obj_t *speed = CreateZzGroup(left, "Read speed");
    lv_obj_set_width(speed, LV_PCT(100));
    g_speed = lv_label_create(speed);
    lv_label_set_text(g_speed, "Not tested yet.");
    g_speed_button = Button(speed, "Test", TestSpeed);

    lv_obj_t *folders = CreateZzGroup(page, "What takes up space");
    lv_obj_set_height(folders, LV_PCT(100));
    lv_obj_set_flex_grow(folders, 1);
    g_table = lv_table_create(folders);
    lv_obj_set_width(g_table, LV_PCT(100));
    lv_obj_set_flex_grow(g_table, 1);
    lv_table_set_column_count(g_table, 3);
    lv_table_set_column_width(g_table, 0, 200);
    lv_table_set_column_width(g_table, 1, 110);
    lv_table_set_column_width(g_table, 2, 80);
    lv_obj_set_style_pad_ver(g_table, 4, LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(g_table, LV_OPA_TRANSP, LV_PART_ITEMS);
    lv_obj_set_style_border_width(g_table, 0, LV_PART_ITEMS);
    g_scan_status = lv_label_create(folders);
    AddZzStyle(g_scan_status, ZZ_STYLE_DIM);
    lv_label_set_text(g_scan_status, "The file system is not available.");
    g_rescan = Button(folders, "Count again", Rescan);

    g_up = ConnectFs(&g_fsd, FSD_SHM_DEFAULT) == ZUZU_OK;
    ShowSpace(NULL);
    StartScan();
    lv_timer_create(ShowSpace, SPACE_MS, NULL);
}
