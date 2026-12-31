/**
 * @file
 * @brief The monitor: starts programs and cleans up after them when they die.
 */

#include "rootsvc.h"
#include <log/client.h>
#include <malloc.h>
#include <msg/client.h>
#include <proto/mon.h>
#include <stdio.h>
#include <string.h>
#include <util/log.h>
#include <util/udbg.h>
#include <zuzu/handle.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>
#include <ztask/ztask.h>

/** @brief Milliseconds to wait before each restart in a row; after the last, give up. */
static const Duration kDelays[] = {0, 100, 500, 2000};
#define MAX_RESTARTS (sizeof(kDelays) / sizeof(kDelays[0]))
/** @brief Milliseconds a program must run for its earlier crashes to be forgotten. */
#define STABLE_MS 60000

/** @brief Start a program: MonStartRequest in, ProtoReply out. */
#define MON_START PROTO_OP(PROTO_USER, 1)

/** @brief Milliseconds between tries to claim the log's admin port. */
#define CLAIM_RETRY_MS 100
/** @brief Most tries to claim it at boot. */
#define CLAIM_TRIES 50

/** @brief A MON_START request. */
typedef struct {
    uint32_t op;               /**< The op. */
    const MonProgram *program; /**< The program, in the caller's memory. */
} MonStartRequest;

/** @brief How a program ended. */
typedef enum {
    DEATH_EXIT,        /**< It exited. */
    DEATH_FAULT,       /**< Its main thread faulted. */
    DEATH_THREAD_FAULT /**< Another of its threads faulted. */
} DeathKind;

/** @brief A running program. */
typedef struct Kitten {
    struct Kitten *next; /**< Next in the list. */
    bool running;        /**< It runs; false while it waits for a restart. */
    bool restart;        /**< Start it again when it crashes. */
    Handle task;         /**< Its main task. */
    Handle space;        /**< Its space. */
    DeathKind death;     /**< How it ended, once it is dead. */
    Err value;           /**< Exit status or fault reason, once it is dead. */
    uint64_t started_ms; /**< Uptime of its last start. */
    uint32_t crashes;    /**< Crashes in a row. */
    LoopTimer timer;     /**< Starts it again. */
    const void *image;   /**< Image in the initrd, or NULL to use image_obj. */
    Handle image_obj;    /**< Memory object with the image, or HANDLE_NONE. */
    size_t image_size;   /**< Image size in bytes. */
    SpawnAttr attr;      /**< Priorities. */
    const char *argv;    /**< Its arguments, stored after the path. */
    size_t argv_len;     /**< Bytes in argv. */
    uint32_t argc;       /**< Strings in argv. */
    char path[];         /**< Its path, then its arguments. */
} Kitten;

static Handle g_port = HANDLE_NONE;
static Loop g_loop;
static uint32_t g_death_bit;
static Kitten *g_kittens;
static Handle g_log_admin = HANDLE_NONE;
static LoopTimer g_claim_timer;
static uint32_t g_claim_tries;

/** @brief Whether a dead program should start again. */
static bool WantsRestart(const Kitten *k)
{
    if (!k->restart)
        return false;
    return k->death != DEATH_EXIT || (k->value != ZUZU_OK && k->value != ERR_NOENT);
}

/** @brief The program with the same base name as @p path, or NULL. */
static const Kitten *FindKitten(const char *path)
{
    for (const Kitten *k = g_kittens; k; k = k->next) {
        if (strcmp(BaseName(k->path), BaseName(path)) == 0)
            return k;
    }
    return NULL;
}

/** @brief Starts a kitten from its stored image. */
static Err StartKitten(Kitten *k)
{
    Spid pid;
    Err rc = k->image ? SpawnProcessAttr(k->image, k->image_size, k->path, k->argv, k->argv_len,
                                         k->argc, &k->attr, &pid, &k->task)
                      : SpawnProcessObjAttr(k->image_obj, k->image_size, k->path, k->argv,
                                            k->argv_len, k->argc, &k->attr, &pid, &k->task);
    if (rc != ZUZU_OK)
        return rc;
    k->space = (Handle)pid;
    k->running = true;
    k->started_ms = GetUptimeMs();

    rc = Bind(EVENT_SPACE, g_loop.event, k->space, g_death_bit);
    if (rc != ZUZU_OK)
        UserspaceDebugLog("monsvc: cannot watch %s: %s", k->path, StrToError(rc));
    return ZUZU_OK;
}

/** @brief Handles MON_START. */
static Err OnStart(Request *r, const void *msg)
{
    (void)r;
    const MonProgram *p = ((const MonStartRequest *)msg)->program;
    if (p->unique && FindKitten(p->path))
        return ERR_DUPLICATE;

    size_t path_size = strlen(p->path) + 1;
    Kitten *k = calloc(1, sizeof(*k) + path_size + p->argv_len);
    if (!k)
        return ERR_NOMEM;
    memcpy(k->path, p->path, path_size);
    char *argv = k->path + path_size;
    memcpy(argv, p->argv, p->argv_len);
    k->argv = argv;
    k->argv_len = p->argv_len;
    k->argc = p->argc;
    k->attr = p->attr;
    k->image = p->image;
    k->image_obj = p->image ? HANDLE_NONE : p->image_obj;
    k->image_size = p->image_size;
    k->restart = p->restart;

    Err rc = StartKitten(k);
    if (rc != ZUZU_OK) {
        free(k);
        return rc;
    }
    if (!k->restart)
        CloseHandle(&k->image_obj);
    k->next = g_kittens;
    g_kittens = k;
    return ZUZU_OK;
}

static const Op kOps[] = {
    {MON_START, sizeof(MonStartRequest), 0, OnStart},
};

/** @brief Checks whether a program is dead, and if so stores how it ended. */
static bool KittenDied(Kitten *k)
{
    uint32_t faulted = 0;
    QueryHandleValue(k->space, QUERY_FAULTED, &faulted);
    if (faulted) {
        TaskWaitResult t = WaitOnTask(k->task, TIMEOUT_POLL);
        bool main_task = t.status == ZUZU_OK && t.outcome == TASK_FAULTED;
        k->death = main_task ? DEATH_FAULT : DEATH_THREAD_FAULT;
        k->value = main_task ? t.value : 0;
        return true;
    }
    SvcResult s = WaitOn(k->space, TIMEOUT_POLL);
    if ((Err)s.r0 != ZUZU_OK)
        return false;
    k->death = DEATH_EXIT;
    k->value = (Err)s.r1;
    return true;
}

/** @brief Tells logsvc how a program ended, unless it exited with status 0. */
static void RecordDeath(const Kitten *k)
{
    char msg[LOG_CRASH_MSG_MAX];
    int n = 0;
    switch (k->death) {
    case DEATH_EXIT:
        if (k->value == 0)
            return;
        n = snprintf(msg, sizeof(msg), "%s exited: status=%d", k->path, (int)k->value);
        break;
    case DEATH_FAULT:
        n = snprintf(msg, sizeof(msg), "%s faulted: reason=%d", k->path, (int)k->value);
        break;
    case DEATH_THREAD_FAULT:
        n = snprintf(msg, sizeof(msg), "%s faulted in a second thread", k->path);
        break;
    }
    if (n <= 0)
        return;
    UserspaceDebugLog("monsvc: %s", msg);
    uint16_t len = (uint16_t)((size_t)n < sizeof(msg) ? (size_t)n : sizeof(msg) - 1);

    for (int attempt = 0; attempt < 2; attempt++) {
        if (g_log_admin < 0 && ClaimLogAdmin(&g_log_admin) != ZUZU_OK)
            return;
        if (LogCrash(g_log_admin, LOG_LEVEL_ERROR, BaseName(k->path), msg, len) != ERR_DEAD)
            return;
        CloseHandle(&g_log_admin);
    }
}

static void OnRestart(void *ctx);

/** @brief Arms a kitten's restart; false if it has crashed too often. */
static bool ScheduleRestart(Kitten *k)
{
    if (k->crashes >= MAX_RESTARTS)
        return false;
    SetLoopTimer(&g_loop, &k->timer, kDelays[k->crashes++], OnRestart, k);
    return true;
}

/** @brief Timer callback: starts a crashed program again. */
static void OnRestart(void *ctx)
{
    Kitten *k = ctx;
    Err rc = StartKitten(k);
    if (rc == ZUZU_OK) {
        UserspaceDebugLog("monsvc: restarted %s", k->path);
        return;
    }
    UserspaceDebugLog("monsvc: cannot restart %s: %s", k->path, StrToError(rc));
    if (ScheduleRestart(k))
        return;

    UserspaceDebugLog("monsvc: giving up on %s", k->path);
    Kitten **at = &g_kittens;
    while (*at && *at != k)
        at = &(*at)->next;
    if (*at)
        *at = k->next;
    CloseHandle(&k->image_obj);
    free(k);
}

/** @brief Loop callback: a program may have died. */
static void OnDeath(void *ctx)
{
    (void)ctx;
    Kitten *dead = NULL;
    for (Kitten **at = &g_kittens; *at;) {
        Kitten *k = *at;
        if (!k->running || !KittenDied(k)) {
            at = &k->next;
            continue;
        }
        *at = k->next;
        DestroyHandle(k->space);
        SysCloseHandle(k->task);
        k->running = false;
        k->next = dead;
        dead = k;
    }
    while (dead) {
        Kitten *k = dead;
        dead = k->next;
        RecordDeath(k);
        if (WantsRestart(k)) {
            if (GetUptimeMs() - k->started_ms >= STABLE_MS)
                k->crashes = 0;
            if (ScheduleRestart(k)) {
                k->next = g_kittens;
                g_kittens = k;
                continue;
            }
            UserspaceDebugLog("monsvc: %s keeps crashing, giving up", k->path);
        }
        CloseHandle(&k->image_obj);
        free(k);
    }
}

/** @brief Timer callback: claims the log's admin port, retrying while logsvc is not up. */
static void OnClaim(void *ctx)
{
    if (g_log_admin >= 0 || ClaimLogAdmin(&g_log_admin) != ERR_NOENT)
        return;
    if (++g_claim_tries < CLAIM_TRIES)
        SetLoopTimer(&g_loop, &g_claim_timer, CLAIM_RETRY_MS, OnClaim, ctx);
}

#ifdef CONFIG_CRASH_TOOL
static char g_crash_name[MON_NAME_MAX];
static LoopTimer g_crash_timer;

/** @brief Timer callback: kills the chosen driver. */
static void OnCrashTimer(void *ctx)
{
    (void)ctx;
    const Kitten *k = FindKitten(g_crash_name);
    if (k && k->running)
        KillTask(k->task);
}

/** @brief Handles MON_CRASH. */
static Err OnCrash(Request *r, const void *msg)
{
    (void)r;
    const MonCrashRequest *req = msg;
    if (strnlen(req->name, sizeof(req->name)) == sizeof(req->name))
        return ERR_BADARG;
    const Kitten *k = FindKitten(req->name);
    if (!k)
        return ERR_NOENT;
    if (!k->restart)
        return ERR_NOPERM;
    strcpy(g_crash_name, req->name);
    SetLoopTimer(&g_loop, &g_crash_timer, req->delay_ms, OnCrashTimer, NULL);
    return ZUZU_OK;
}

static const Op kCrashOps[] = {
    {MON_CRASH, sizeof(MonCrashRequest), 0, OnCrash},
};

/** @brief Serves MON_SERVICE. */
static Err StartCrashServer(void)
{
    static Server server;
    return StartServer(
        &server, &g_loop,
        &(ServerSpec){.name = MON_SERVICE, .ops = kCrashOps, .op_count = OP_COUNT(kCrashOps)});
}
#else
static Err StartCrashServer(void) { return ZUZU_OK; }
#endif

/** @brief The monitor thread. */
static void MonitorMain(void *arg)
{
    (void)arg;
    static Server server;
    Err rc = InitLoop(&g_loop);
    if (rc == ZUZU_OK)
        rc = ReserveLoopBit(&g_loop, OnDeath, NULL, &g_death_bit);
    if (rc == ZUZU_OK)
        rc = StartServer(&server, &g_loop,
                         &(ServerSpec){.port = &g_port, .ops = kOps, .op_count = OP_COUNT(kOps)});
    if (rc == ZUZU_OK) {
        Err crash_rc = StartCrashServer();
        if (crash_rc != ZUZU_OK)
            UserspaceDebugLog("monsvc: no crash tool: %s", StrToError(crash_rc));
        SetLoopTimer(&g_loop, &g_claim_timer, CLAIM_RETRY_MS, OnClaim, NULL);
        rc = RunLoop(&g_loop);
    }
    UserspaceDebugLog("monsvc: stopped: %s", StrToError(rc));
    Quit(rc);
}

Err StartMonitor(void)
{
    TRY(CreatePort(&g_port));
    return SpawnDetachedZTask(MonitorMain, NULL, 0);
}

Err MonitorProgram(const MonProgram *program)
{
    MonStartRequest req = {.op = MON_START, .program = program};
    return CallService(g_port, &req, sizeof(req), NULL, 0);
}
