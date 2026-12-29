/**
 * @file
 * @brief The monitor: starts programs and cleans up after them when they die.
 */

#include "rootsvc.h"
#include <log/client.h>
#include <malloc.h>
#include <msg/client.h>
#include <stdio.h>
#include <string.h>
#include <util/log.h>
#include <util/udbg.h>
#include <zuzu/handle.h>
#include <zuzu/zuzu.h>
#include <ztask/ztask.h>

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
    Handle task;         /**< Its main task. */
    Handle space;        /**< Its space. */
    DeathKind death;     /**< How it ended, once it is dead. */
    Err value;           /**< Exit status or fault reason, once it is dead. */
    char path[];         /**< Its path. */
} Kitten;

static Handle g_port = HANDLE_NONE;
static Loop g_loop;
static uint32_t g_death_bit;
static Kitten *g_kittens;
static Handle g_log_admin = HANDLE_NONE;
static LoopTimer g_claim_timer;
static uint32_t g_claim_tries;

/** @brief Whether a program with the same base name as @p path runs. */
static bool KittenNamed(const char *path)
{
    for (const Kitten *k = g_kittens; k; k = k->next) {
        if (strcmp(BaseName(k->path), BaseName(path)) == 0)
            return true;
    }
    return false;
}

/** @brief Handles MON_START. */
static Err OnStart(Request *r, const void *msg)
{
    (void)r;
    const MonProgram *p = ((const MonStartRequest *)msg)->program;
    if (p->unique && KittenNamed(p->path))
        return ERR_DUPLICATE;

    size_t size = strlen(p->path) + 1;
    Kitten *k = malloc(sizeof(*k) + size);
    if (!k)
        return ERR_NOMEM;
    memcpy(k->path, p->path, size);

    Spid pid;
    Err rc = p->image ? SpawnProcessAttr(p->image, p->image_size, p->path, p->argv, p->argv_len,
                                         p->argc, &p->attr, &pid, &k->task)
                      : SpawnProcessObjAttr(p->image_obj, p->image_size, p->path, p->argv,
                                            p->argv_len, p->argc, &p->attr, &pid, &k->task);
    if (rc != ZUZU_OK) {
        free(k);
        return rc;
    }
    k->space = (Handle)pid;
    k->next = g_kittens;
    g_kittens = k;

    rc = Bind(EVENT_SPACE, g_loop.event, k->space, g_death_bit);
    if (rc != ZUZU_OK)
        UserspaceDebugLog("monsvc: cannot watch %s: %s", k->path, StrToError(rc));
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

/** @brief Loop callback: a program may have died. */
static void OnDeath(void *ctx)
{
    (void)ctx;
    Kitten *dead = NULL;
    for (Kitten **at = &g_kittens; *at;) {
        Kitten *k = *at;
        if (!KittenDied(k)) {
            at = &k->next;
            continue;
        }
        *at = k->next;
        DestroyHandle(k->space);
        SysCloseHandle(k->task);
        k->next = dead;
        dead = k;
    }
    while (dead) {
        Kitten *k = dead;
        dead = k->next;
        RecordDeath(k);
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
