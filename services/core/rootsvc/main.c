#include "rootsvc.h"
#include <cpio.h>
#include <fs/fsd_client.h>
#include <msg/client.h>
#include <proto/name.h>
#include <string.h>
#include <util/spawn.h>
#include <util/udbg.h>
#include <ztask/ztask.h>
#include <zuzu/bootinfo.h>
#include <zuzu/err.h>
#include <zuzu/syspage.h>
#include <zuzu/tls.h>
#include <zuzu/user_layout.h>
#include <zuzu/zuzu.h>

#define STACK_SIZE (16 * 1024)
#define INITRD_VA (USER_MMAP_BASE + (MAX_TCB_PAGES * PAGE_SIZE))
#define SD_SERVICES_MANIFEST "/system/services.manifest"
#define MANIFEST_PATH_MAX 64
#define MANIFEST_ARGS_MAX 192

typedef enum {
    SOURCE_INITRD,
    SOURCE_SD,
} ImageSource;

static FsdConn g_fsd;
const BootInfo *g_bootinfo;

/** @brief argv for a manifest entry: strings back to back, as SpawnProcessAttr() takes them. */
typedef struct {
    char buf[MANIFEST_ARGS_MAX]; /**< argv[0] is the program's base name. */
    size_t len;                  /**< Bytes used in buf. */
    uint32_t argc;               /**< Strings in buf. */
} KittenArgs;

static void SpawnKitten(const void *zxf_data, size_t zxf_size, const char *path,
                        const SpawnAttr *attr, const KittenArgs *args, bool restart)
{
    Err rc = MonitorProgram(&(MonProgram){.path = path,
                                          .argv = args->buf,
                                          .argv_len = args->len,
                                          .argc = args->argc,
                                          .attr = *attr,
                                          .image = zxf_data,
                                          .image_size = zxf_size,
                                          .restart = restart});
    if (rc != ZUZU_OK) {
        UserspaceDebugLog("rootsvc: failed to spawn %s: %d", path, rc);
        return;
    }
    UserspaceDebugLog("rootsvc: spawned %s", path);
}

static void SpawnKittenFromSd(const char *path, const SpawnAttr *attr, const KittenArgs *args,
                              bool restart)
{
    char sd_path[MANIFEST_PATH_MAX + 1];
    size_t n = strlen(path);
    if (n >= MANIFEST_PATH_MAX)
        return;
    sd_path[0] = '/';
    memcpy(sd_path + 1, path, n + 1);

    Handle obj;
    size_t len;
    Err rc = ReadImageFile(&g_fsd, sd_path, &obj, &len);
    if (rc != ZUZU_OK) {
        UserspaceDebugLog("rootsvc: missing SD program %s: %d", sd_path, rc);
        return;
    }

    rc = MonitorProgram(&(MonProgram){.path = path,
                                      .argv = args->buf,
                                      .argv_len = args->len,
                                      .argc = args->argc,
                                      .attr = *attr,
                                      .image_obj = obj,
                                      .image_size = len,
                                      .unique = args->argc == 1,
                                      .restart = restart});
    if (rc == ERR_DUPLICATE) {
        SysCloseHandle(obj);
        UserspaceDebugLog("rootsvc: %s already runs, skipping SD copy", path);
        return;
    }
    if (rc != ZUZU_OK) {
        SysCloseHandle(obj);
        UserspaceDebugLog("rootsvc: failed to spawn %s: %d", sd_path, rc);
        return;
    }
    UserspaceDebugLog("rootsvc: spawned %s from SD", sd_path);
}

const char *BaseName(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

/** @brief Put @p n bytes of @p s into @p a as one more argv string; false if they don't fit. */
static bool ArgsPut(KittenArgs *a, const char *s, size_t n)
{
    if (a->len + n + 1 > sizeof(a->buf))
        return false;
    memcpy(a->buf + a->len, s, n);
    a->buf[a->len + n] = '\0';
    a->len += n + 1;
    a->argc++;
    return true;
}

/** @brief argv from the program's base name and the space-separated words in [p, end). */
static bool ParseManifestArgs(const char *path, const char *p, const char *end, KittenArgs *a)
{
    a->len = 0;
    a->argc = 0;
    const char *name = BaseName(path);
    if (!ArgsPut(a, name, strlen(name)))
        return false;
    while (p && p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r'))
            p++;
        const char *w = p;
        while (p < end && *p != ' ' && *p != '\t' && *p != '\r')
            p++;
        if (p > w && !ArgsPut(a, w, (size_t)(p - w)))
            return false;
    }
    return true;
}

static bool VersionOk(void)
{
    const Syspage *sp = (const Syspage *)SYSPAGE_VA;
    return sp->kernel_ver >= 0x00020000; /* major minor patch: gotta be at least 0x00 00 02 00 */
}

static bool ParseUint(const char *s, const char *end, int32_t *out)
{
    if (s >= end)
        return false;
    int32_t v = 0;
    for (; s < end; s++) {
        if (*s < '0' || *s > '9')
            return false;
        v = (v * 10) + (*s - '0');
        if (v > 255)
            return false;
    }
    *out = v;
    return true;
}

static bool FlagSet(const char *p, const char *end, const char *name)
{
    size_t nlen = strlen(name);
    while (p < end) {
        const char *tok_end = p;
        while (tok_end < end && *tok_end != ',')
            tok_end++;
        if ((size_t)(tok_end - p) == nlen && strncmp(p, name, nlen) == 0)
            return true;
        p = tok_end + 1;
    }
    return false;
}

static bool ParseFlags(const char *p, const char *end, SpawnAttr *attr)
{
    while (p < end) {
        const char *tok_end = p;
        while (tok_end < end && *tok_end != ',')
            tok_end++;
        size_t len = (size_t)(tok_end - p);
        if (len > 5 && strncmp(p, "prio=", 5) == 0) {
            if (!ParseUint(p + 5, tok_end, &attr->prio))
                return false;
        } else if (len > 8 && strncmp(p, "maxprio=", 8) == 0) {
            if (!ParseUint(p + 8, tok_end, &attr->max_prio))
                return false;
        }
        p = tok_end + 1;
    }
    return true;
}

#define MAX_AWAITED 16
#define AWAIT_TIMEOUT_MS 3000

static char g_awaited[MAX_AWAITED][NAME_MAX_LEN];
static uint32_t g_awaited_count;

static void AwaitServices(void)
{
    for (uint32_t i = 0; i < g_awaited_count; i++) {
        Handle h;
        Err rc = FindService(g_awaited[i], AWAIT_TIMEOUT_MS, &h);
        if (rc != ZUZU_OK)
            UserspaceDebugLog("rootsvc: %s never registered, continuing", g_awaited[i]);
        CloseHandle(&h);
    }
}

static void SpawnPass(const char *manifest, size_t manifest_size, ImageSource source,
                      bool late_pass)
{
    const void *initrd_base = (const void *)INITRD_VA;
    size_t initrd_size = g_bootinfo->initrd_size;

    const char *line = manifest;
    const char *end = line + manifest_size;

    while (line < end) {
        const char *line_end = line;
        while (line_end < end && *line_end != '\n')
            line_end++;
        size_t line_len = (size_t)(line_end - line);
        const char *next = line_end + 1;

        const char *pipe = line_len ? memchr(line, '|', line_len) : NULL;
        if (line_len == 0 || line[0] == '#' || !pipe) {
            line = next;
            continue;
        }

        size_t path_len = (size_t)(pipe - line);
        char path[MANIFEST_PATH_MAX];
        if (path_len >= sizeof(path)) {
            line = next;
            continue;
        }
        memcpy(path, line, path_len);
        path[path_len] = '\0';

        const char *role = pipe + 1;
        const char *field_end = memchr(role, '|', (size_t)(line_end - role));
        const char *svc_path = field_end ? field_end + 1 : NULL;
        if (!field_end)
            field_end = line_end;
        const char *svc_end = line_end;
        const char *arg_start = NULL;
        if (svc_path) {
            const char *bar = memchr(svc_path, '|', (size_t)(line_end - svc_path));
            if (bar) {
                svc_end = bar;
                arg_start = bar + 1;
            }
        }
        KittenArgs args;
        if (!ParseManifestArgs(path, arg_start, line_end, &args)) {
            UserspaceDebugLog("rootsvc: arguments too long for %s, skipping", path);
            line = next;
            continue;
        }

        SpawnAttr attr = {.prio = SPAWN_PRIO_INHERIT, .max_prio = SPAWN_PRIO_INHERIT};
        const char *colon = memchr(role, ':', (size_t)(field_end - role));
        bool late = false;
        bool restart = false;
        if (colon) {
            if (!ParseFlags(colon + 1, field_end, &attr)) {
                UserspaceDebugLog("rootsvc: bad flags for %s, skipping", path);
                line = next;
                continue;
            }
            late = FlagSet(colon + 1, field_end, "late");
            restart = FlagSet(colon + 1, field_end, "restart");
        }

        if (strncmp(role, "file", 4) == 0 || late != late_pass) {
            line = next;
            continue;
        }

        if (source == SOURCE_SD) {
            SpawnKittenFromSd(path, &attr, &args, restart);
        } else {
            const void *zxf_data;
            size_t zxf_size;
            if (!CpioFind(initrd_base, initrd_size, path, &zxf_data, &zxf_size)) {
                UserspaceDebugLog("rootsvc: missing boot program %s", path);
                line = next;
                continue;
            }
            SpawnKitten(zxf_data, zxf_size, path, &attr, &args, restart);
        }

        if (!late_pass && svc_path && svc_path < svc_end && g_awaited_count < MAX_AWAITED) {
            size_t n = (size_t)(svc_end - svc_path);
            while (n > 0 && (svc_path[n - 1] == '\r' || svc_path[n - 1] == ' '))
                n--;
            if (n > 0 && n < NAME_MAX_LEN) {
                memcpy(g_awaited[g_awaited_count], svc_path, n);
                g_awaited[g_awaited_count][n] = '\0';
                g_awaited_count++;
            }
        }

        line = next;
    }
}

static bool OpenSdManifest(Handle *obj, const char **data, size_t *size)
{
    Err rc = ConnectFs(&g_fsd, FSD_SHM_DEFAULT);
    if (rc != ZUZU_OK) {
        UserspaceDebugLog("rootsvc: fsd unavailable (%d), no SD services", rc);
        return false;
    }

    rc = ReadImageFile(&g_fsd, SD_SERVICES_MANIFEST, obj, size);
    if (rc != ZUZU_OK) {
        UserspaceDebugLog("rootsvc: no %s (%d), no SD services", SD_SERVICES_MANIFEST, rc);
        return false;
    }

    void *view = MapMem(*obj, 0, PROT_READ);
    if (IsErrPtr(view)) {
        SysCloseHandle(*obj);
        return false;
    }
    *data = (const char *)view;
    return true;
}

static void SpawnStages(void)
{
    const void *boot_manifest;
    size_t boot_size;
    if (!CpioFind((const void *)INITRD_VA, g_bootinfo->initrd_size, "boot.manifest", &boot_manifest,
                  &boot_size)) {
        UserspaceDebugLog("rootsvc: no boot.manifest in initrd");
        return;
    }

    SpawnPass(boot_manifest, boot_size, SOURCE_INITRD, false);
    AwaitServices();

    Handle sd_obj = -1;
    const char *sd_manifest = NULL;
    size_t sd_size = 0;
    if (OpenSdManifest(&sd_obj, &sd_manifest, &sd_size)) {
        g_awaited_count = 0;
        SpawnPass(sd_manifest, sd_size, SOURCE_SD, false);
        AwaitServices();
    }

    SpawnPass(boot_manifest, boot_size, SOURCE_INITRD, true);

    if (sd_manifest) {
        SpawnPass(sd_manifest, sd_size, SOURCE_SD, true);
        UnmapMem((void *)(uintptr_t)sd_manifest);
        SysCloseHandle(sd_obj);
    }
    DisconnectFs(&g_fsd);
}

/** @brief Thread that serves names and devices. */
static void ServicesMain(void *arg)
{
    (void)arg;
    static Loop loop;
    Err rc = InitLoop(&loop);
    if (rc == ZUZU_OK)
        rc = NamesStart(&loop);
    if (rc == ZUZU_OK)
        rc = DevicesStart(&loop);
    if (rc == ZUZU_OK)
        rc = RunLoop(&loop);
    UserspaceDebugLog("rootsvc: services stopped: %s", StrToError(rc));
    Quit(rc);
}

int main(void)
{
    UserspaceDebugLog("rootsvc: started");
    if (!VersionOk()) {
        UserspaceDebugLog("rootsvc: kernel too old");
        Quit(ERR_BADARG);
    }

    Handle names;
    if (CreatePort(&names) != ZUZU_OK || names != NAME_PORT) {
        UserspaceDebugLog("rootsvc: name port is %d", names);
        Quit(ERR_BADARG);
    }

    g_bootinfo = (const BootInfo *)USER_BOOTINFO_VA;

    Err rc = StartMonitor();
    if (rc != ZUZU_OK) {
        UserspaceDebugLog("rootsvc: no monitor: %s", StrToError(rc));
        Quit(rc);
    }

    SpawnDetachedZTask(ServicesMain, NULL, STACK_SIZE);

    SpawnStages();
    UserspaceDebugLog("rootsvc: boot finished");
    Quit(ZUZU_OK);
}
