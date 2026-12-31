/**
 * @file
 * @brief msgtest: libmsg regression suite.
 *
 * The service runs on a second task of this program. Clients that have to die are this same
 * binary, spawned with the name of what to do. Ends with "msgtest: PASSED" or "msgtest: FAILED".
 */

#include <driver/device.h>
#include <fs/fsd_client.h>
#include <msg/client.h>
#include <msg/session.h>
#include <proto/device.h>
#include <proto/name.h>
#include <proto/session.h>
#include <stdio.h>
#include <string.h>
#include <util/spawn.h>
#include <ztask/primitives.h>
#include <zuzu/msg.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

#define NAME "/svc/msgtest"
#define SELF "/bin/msgtest"
#define CHILD_NAME "/svc/msgtest-child"
#define PAGE 4096u
#define MAX_SESSIONS 8
#define WAIT_MS 3000
/* More rounds than a handle table has slots. */
#define LEAK_ROUNDS 1200
#define REFUSE 0xBADu

enum {
    OP_ADD = PROTO_OP(PROTO_USER, 1),
    OP_DROP,  /* never takes the handle sent along */
    OP_FILL,  /* writes to the memory sent along */
    OP_EVENT, /* replies with a handle */
    OP_FAIL,  /* returns an error without replying */
    OP_TINY,  /* replies with less than a status */
    OP_WAIT,  /* deferred until OP_WAKE */
    OP_WAKE,
    OP_COUNT_UP, /* session op */
    OP_END,      /* session op; the service hangs up */
};

typedef struct {
    uint32_t op;
    uint32_t a;
    uint32_t b;
} AddRequest;
PROTO_REQUEST(AddRequest);

typedef struct {
    Err status;
    uint32_t sum;
} AddReply;
PROTO_REPLY(AddReply);

typedef struct {
    uint32_t op;
    uint32_t start;
} StartRequest;
PROTO_REQUEST(StartRequest);

typedef struct {
    uint32_t count;
} Counter;

static volatile uint32_t g_closed;
static volatile bool g_waiting;
static Deferred g_deferred;
static Server g_server;
static Handle g_event = HANDLE_NONE;
static int g_failed;
static int g_checks;

static void Check(bool ok, const char *what, int line)
{
    g_checks++;
    if (ok)
        return;
    g_failed++;
    printf("FAIL line %d: %s\n", line, what);
}

#define CHECK(cond) Check((cond), #cond, __LINE__)
#define CHECK_ERR(expr, want) CheckErr((expr), (want), #expr, __LINE__)

static void CheckErr(Err got, Err want, const char *what, int line)
{
    Check(got == want, what, line);
    if (got != want)
        printf("  got %d, want %d\n", (int)got, (int)want);
}

static bool WaitFor(volatile uint32_t *value, uint32_t want)
{
    for (int i = 0; i < WAIT_MS / 10 && *value != want; i++)
        Sleep(10);
    return *value == want;
}

/* ---- the service ---- */

static Err OnAdd(Request *r, const void *msg)
{
    const AddRequest *req = msg;
    AddReply rep = {.sum = req->a + req->b};
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnDrop(Request *r, const void *msg)
{
    (void)r;
    (void)msg;
    return ZUZU_OK;
}

static Err OnFill(Request *r, const void *msg)
{
    (void)msg;
    Handle mem;
    Shm shm;
    TRY(TakeRequestHandle(r, &mem));
    Err rc = MapSharedMemory(&shm, mem, PROT_READ | PROT_WRITE);
    if (rc != ZUZU_OK) {
        CloseHandle(&mem);
        return rc;
    }
    memset(shm.ptr, 0x5A, shm.size);
    FreeSharedMemory(&shm);
    return ZUZU_OK;
}

static Err OnEvent(Request *r, const void *msg)
{
    (void)msg;
    return ReplyWithHandle(r, NULL, 0, g_event, PERM_SEND);
}

static Err OnFail(Request *r, const void *msg)
{
    (void)r;
    (void)msg;
    return ERR_IO;
}

static Err OnTiny(Request *r, const void *msg)
{
    (void)msg;
    return ReplyMessage(r, "x", 1);
}

static Err OnWait(Request *r, const void *msg)
{
    (void)msg;
    TRY(DeferRequest(r, &g_deferred));
    g_waiting = true;
    return ZUZU_OK;
}

static Err OnWake(Request *r, const void *msg)
{
    (void)r;
    (void)msg;
    AddReply rep = {.sum = 77};
    g_waiting = false;
    return ReplyDeferred(&g_deferred, &rep, sizeof(rep));
}

static Err OnCountUp(Request *r, const void *msg)
{
    (void)msg;
    Counter *c = r->session->state;
    AddReply rep = {.sum = ++c->count};
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnEnd(Request *r, const void *msg)
{
    (void)msg;
    EndSession(r->session);
    return ZUZU_OK;
}

static Err OnStart(Request *r, const void *msg)
{
    const StartRequest *req = msg;
    if (req->start == REFUSE)
        return ERR_NOPERM;
    Counter *c = r->session->state;
    c->count = req->start;
    return ZUZU_OK;
}

static void OnBell(Session *s)
{
    uint32_t *words = s->shm.ptr;
    if (words[0] == words[1])
        return;
    words[1] = words[0];
    NotifySession(s);
}

static void OnClose(Session *s)
{
    (void)s;
    g_closed++;
}

static const Op kOps[] = {
    {OP_ADD, sizeof(AddRequest), 0, OnAdd},
    {OP_DROP, 0, 0, OnDrop},
    {OP_FILL, 0, OP_HANDLE, OnFill},
    {OP_EVENT, 0, 0, OnEvent},
    {OP_FAIL, 0, 0, OnFail},
    {OP_TINY, 0, 0, OnTiny},
    {OP_WAIT, 0, 0, OnWait},
    {OP_WAKE, 0, 0, OnWake},
    {OP_COUNT_UP, 0, OP_SESSION, OnCountUp},
    {OP_END, 0, OP_SESSION, OnEnd},
};

static const SessionClass kSessions = {
    .state_size = sizeof(Counter),
    .max = MAX_SESSIONS,
    .shm_min = PAGE,
    .shm_max = 4 * PAGE,
    .start_min_len = sizeof(StartRequest),
    .on_start = OnStart,
    .on_bell = OnBell,
    .on_close = OnClose,
};

static const ServerSpec kSpec = {
    .name = NAME, .ops = kOps, .op_count = OP_COUNT(kOps), .sessions = &kSessions};

static void Serve(void *arg)
{
    (void)arg;
    Loop loop;
    if (InitLoop(&loop) == ZUZU_OK && StartServer(&g_server, &loop, &kSpec) == ZUZU_OK)
        RunLoop(&loop);
    printf("msgtest: the service stopped\n");
}

/* ---- the clients ---- */

static Err Simple(Handle port, uint32_t op)
{
    ProtoRequest req = {.op = op};
    return CallService(port, &req, sizeof(req), NULL, 0);
}

static Err Open(Conn *c, uint32_t start, size_t shm_size, Loop *loop, LoopFn on_bell, void *ctx)
{
    StartRequest req = {.op = SESSION_START, .start = start};
    CallSpec call = {.req = &req, .req_len = sizeof(req)};
    return OpenConnection(c, &(ConnSpec){.service = NAME,
                                         .timeout = WAIT_MS,
                                         .shm_size = shm_size,
                                         .start = &call,
                                         .loop = loop,
                                         .on_bell = on_bell,
                                         .ctx = ctx});
}

static void TestOps(Handle port)
{
    AddRequest add = {.op = OP_ADD, .a = 2, .b = 40};
    AddReply sum = {0};
    CHECK_ERR(CallService(port, &add, sizeof(add), &sum, sizeof(sum)), ZUZU_OK);
    CHECK(sum.sum == 42);
    CHECK_ERR(CallService(port, &add, 8, &sum, sizeof(sum)), ERR_BADARG);
    CHECK_ERR(CallService(port, &add, 2, NULL, 0), ERR_BADARG);
    CHECK_ERR(CallService(port, NULL, 0, NULL, 0), ERR_BADARG);
    CHECK_ERR(CallService(port, &add, MSG_BUF_SIZE + 1, NULL, 0), ERR_OVERFLOW);
    CHECK_ERR(Simple(port, PROTO_OP(PROTO_USER, 999)), ERR_NOSYS);
    CHECK_ERR(Simple(port, OP_FAIL), ERR_IO);
    CHECK_ERR(Simple(port, OP_TINY), ERR_MALFORMED);

    ProtoRequest req = {.op = OP_DROP};
    CHECK_ERR(CallService(port, &req, sizeof(req), &sum, sizeof(sum)), ERR_MALFORMED);
    Handle none;
    CallSpec call = {.req = &req, .req_len = sizeof(req), .take = &none};
    CHECK_ERR(CallServiceEx(port, &call), ERR_MALFORMED);
    CHECK(none == HANDLE_NONE);
}

static void TestHandles(Handle port)
{
    CHECK_ERR(Simple(port, OP_FILL), ERR_BADARG);

    Shm shm;
    CHECK_ERR(CreateSharedMemory(&shm, 100), ZUZU_OK);
    CHECK(shm.size == PAGE);
    ProtoRequest req = {.op = OP_FILL};
    CallSpec call = {
        .req = &req, .req_len = sizeof(req), .give = &shm.mem, .give_perms = PERM_MAP | PERM_WRITE};
    CHECK_ERR(CallServiceEx(port, &call), ZUZU_OK);
    const uint8_t *bytes = shm.ptr;
    CHECK(bytes[0] == 0x5A && bytes[PAGE - 1] == 0x5A);

    Handle got;
    req.op = OP_EVENT;
    call = (CallSpec){.req = &req, .req_len = sizeof(req), .take = &got};
    CHECK_ERR(CallServiceEx(port, &call), ZUZU_OK);
    CHECK_ERR(Signal(got, 1, false), ZUZU_OK);
    CHECK(WaitOnEvent(g_event, WAIT_MS, 1, false).status == ZUZU_OK);
    CloseHandle(&got);

    static const uint32_t kTries[] = {OP_DROP, OP_FAIL, PROTO_OP(PROTO_USER, 999), SESSION_BELL};
    Err want[] = {ZUZU_OK, ERR_IO, ERR_NOSYS, ERR_NOTCONN};
    for (uint32_t t = 0; t < 4; t++) {
        uint32_t bad = 0;
        for (int i = 0; i < LEAK_ROUNDS; i++) {
            req.op = kTries[t];
            call = (CallSpec){
                .req = &req, .req_len = sizeof(req), .give = &shm.mem, .give_perms = PERM_MAP};
            bad += CallServiceEx(port, &call) != want[t];
        }
        CHECK(bad == 0);
    }
    for (int i = 0; i < LEAK_ROUNDS; i++) {
        req.op = OP_EVENT;
        if (Simple(port, OP_EVENT) != ZUZU_OK) {
            CHECK(!"unwanted reply handle leaked");
            break;
        }
    }
    FreeSharedMemory(&shm);
    FreeSharedMemory(&shm);
}

typedef struct {
    Handle port;
    Err rc;
    uint32_t sum;
} Waiter;

static void WaitCall(void *arg)
{
    Waiter *w = arg;
    ProtoRequest req = {.op = OP_WAIT};
    AddReply rep = {0};
    w->rc = CallService(w->port, &req, sizeof(req), &rep, sizeof(rep));
    w->sum = rep.sum;
}

static bool Deferring(void)
{
    for (int i = 0; i < WAIT_MS / 10 && !g_waiting; i++)
        Sleep(10);
    return g_waiting;
}

static void TestDefer(Handle port)
{
    Waiter w = {.port = port, .rc = ERR_IO};
    ZTask *t = SpawnZTask(WaitCall, &w, 0);
    CHECK(t != NULL);
    CHECK(Deferring());
    AddRequest add = {.op = OP_ADD, .a = 1, .b = 1};
    AddReply sum;
    CHECK_ERR(CallService(port, &add, sizeof(add), &sum, sizeof(sum)), ZUZU_OK);
    CHECK_ERR(Simple(port, OP_WAKE), ZUZU_OK);
    CHECK_ERR(JoinZTask(t, WAIT_MS, NULL), ZUZU_OK);
    CHECK_ERR(w.rc, ZUZU_OK);
    CHECK(w.sum == 77);
    CHECK_ERR(Simple(port, OP_WAKE), ERR_BADARG);

    ProtoRequest req = {.op = OP_WAIT};
    CallSpec call = {.req = &req, .req_len = sizeof(req), .timeout = 50};
    CHECK_ERR(CallServiceEx(port, &call), ERR_TIMEOUT);
    CHECK_ERR(Simple(port, OP_WAKE), ERR_DEAD);
}

static void Bump(void *ctx) { ++*(uint32_t *)ctx; }

static void TestLoop(void)
{
    Loop loop;
    CHECK_ERR(InitLoop(&loop), ZUZU_OK);
    uint32_t early = 0, late = 0, never = 0, bell = 0, after = 0;
    LoopTimer a = {0}, b = {0}, c = {0};
    uint64_t start = GetUptimeMs();
    SetLoopTimer(&loop, &b, 60, Bump, &late);
    SetLoopTimer(&loop, &a, 20, Bump, &early);
    SetLoopTimer(&loop, &c, 30, Bump, &never);
    CancelLoopTimer(&loop, &c);
    SetLoopPassHandler(&loop, Bump, &after);
    CHECK_ERR(StepLoop(&loop, WAIT_MS), ZUZU_OK);
    CHECK(early == 1 && late == 0 && GetUptimeMs() - start >= 20);
    CHECK_ERR(StepLoop(&loop, WAIT_MS), ZUZU_OK);
    CHECK(late == 1 && never == 0 && after == 2 && GetUptimeMs() - start >= 60);

    uint32_t bit;
    CHECK_ERR(AddLoopBell(&loop, Bump, &bell, &bit), ZUZU_OK);
    CHECK_ERR(Signal(loop.event, 1u << bit, false), ZUZU_OK);
    CHECK_ERR(StepLoop(&loop, WAIT_MS), ZUZU_OK);
    CHECK(bell == 1);
    RemoveLoopSource(&loop, bit);
    CHECK_ERR(Signal(loop.event, 1u << bit, false), ZUZU_OK);
    CHECK_ERR(StepLoop(&loop, TIMEOUT_POLL), ZUZU_OK);
    CHECK(bell == 1);
    CHECK_ERR(StepLoop(&loop, 10), ERR_TIMEOUT);

    Handle port;
    CHECK_ERR(CreatePort(&port), ZUZU_OK);
    CHECK_ERR(AddLoopSource(&loop, EVENT_PORT, port, Bump, &bell, &bit), ZUZU_OK);
    uint32_t bound = bit;
    RemoveLoopSource(&loop, bit);
    CHECK_ERR(AddLoopBell(&loop, Bump, &bell, &bit), ZUZU_OK);
    CHECK(bit != bound);
    CloseHandle(&port);
    CloseHandle(&loop.event);
}

static void TestSessions(Handle port)
{
    uint32_t closed = g_closed;
    CHECK_ERR(Simple(port, OP_COUNT_UP), ERR_NOTCONN);
    CHECK_ERR(Simple(port, SESSION_START), ERR_NOTCONN);

    Conn a, b;
    CHECK_ERR(Open(&a, 10, 0, NULL, NULL, NULL), ZUZU_OK);
    CHECK_ERR(Open(&b, 20, 2 * PAGE, NULL, NULL, NULL), ZUZU_OK);
    CHECK(a.shm.size == PAGE && b.shm.size == 2 * PAGE);
    ProtoRequest up = {.op = OP_COUNT_UP};
    AddReply rep = {0};
    CHECK_ERR(CallService(a.port, &up, sizeof(up), &rep, sizeof(rep)), ZUZU_OK);
    CHECK(rep.sum == 11);
    CHECK_ERR(CallService(b.port, &up, sizeof(up), &rep, sizeof(rep)), ZUZU_OK);
    CHECK(rep.sum == 21);
    CHECK_ERR(Simple(a.port, SESSION_OPEN), ERR_DUPLICATE);
    StartRequest again = {.op = SESSION_START};
    CHECK_ERR(CallService(a.port, &again, sizeof(again), NULL, 0), ERR_DUPLICATE);
    CHECK_ERR(NotifyConnection(&a), ERR_NOTCONN);

    CloseConnection(&a);
    CloseConnection(&a);
    CHECK(WaitFor(&g_closed, closed + 1));
    CHECK_ERR(Simple(b.port, OP_END), ZUZU_OK);
    CHECK(WaitFor(&g_closed, closed + 2));
    CHECK_ERR(Simple(b.port, OP_COUNT_UP), ERR_NOTCONN);
    CloseConnection(&b);

    CHECK_ERR(Open(&a, REFUSE, 0, NULL, NULL, NULL), ERR_NOPERM);
    CHECK(!a.open && a.port == HANDLE_NONE);
    CHECK_ERR(Open(&a, 0, 5 * PAGE, NULL, NULL, NULL), ERR_OVERFLOW);
    CHECK_ERR(OpenConnection(&a, &(ConnSpec){.service = NAME}), ERR_BADARG);
    CHECK_ERR(OpenConnection(&a, &(ConnSpec){.service = "/svc/nothing", .timeout = 30}), ERR_NOENT);

    Conn many[MAX_SESSIONS];
    for (uint32_t i = 0; i < MAX_SESSIONS; i++)
        CHECK_ERR(Open(&many[i], i, 0, NULL, NULL, NULL), ZUZU_OK);
    CHECK_ERR(Open(&a, 0, 0, NULL, NULL, NULL), ERR_BUSY);
    for (uint32_t i = 0; i < MAX_SESSIONS; i++)
        CloseConnection(&many[i]);
    CHECK(WaitFor(&g_closed, closed + 2 + MAX_SESSIONS));

    uint32_t bad = 0;
    for (int i = 0; i < LEAK_ROUNDS; i++) {
        bad += Open(&a, 0, 0, NULL, NULL, NULL) != ZUZU_OK;
        CloseConnection(&a);
    }
    CHECK(bad == 0);
    CHECK(WaitFor(&g_closed, closed + 2 + MAX_SESSIONS + LEAK_ROUNDS));
    CHECK(g_server.open == 0);
}

static void TestBells(void)
{
    Loop loop;
    uint32_t rung = 0;
    Conn c;
    CHECK_ERR(InitLoop(&loop), ZUZU_OK);
    CHECK_ERR(Open(&c, 0, 0, &loop, Bump, &rung), ZUZU_OK);
    volatile uint32_t *words = c.shm.ptr;
    for (uint32_t i = 1; i <= 100 && c.open; i++) {
        words[0] = i;
        CHECK_ERR(NotifyConnection(&c), ZUZU_OK);
        CHECK_ERR(StepLoop(&loop, WAIT_MS), ZUZU_OK);
        CHECK(words[1] == i && rung == i);
    }
    CloseConnection(&c);
    CloseHandle(&loop.event);
}

/* ---- clients that die ---- */

static int Child(const char *what)
{
    if (strcmp(what, "name") == 0) {
        Handle named;
        TRY(CreatePort(&named));
        return RegisterService(CHILD_NAME, named);
    }
    if (strcmp(what, "wait") == 0) {
        Handle port;
        TRY(FindService(NAME, WAIT_MS, &port));
        return Simple(port, OP_WAIT);
    }
    Conn c;
    TRY(Open(&c, 0, 0, NULL, NULL, NULL));
    if (strcmp(what, "hang") == 0)
        Sleep(TIMEOUT_INFINITE);
    return 0;
}

static Err SpawnSelf(Handle image, size_t size, const char *what, Handle *space, Handle *task)
{
    char args[32];
    int n = snprintf(args, sizeof(args), "msgtest%c%s", 0, what) + 1;
    return SpawnProcessObj(image, size, "msgtest", args, (size_t)n, 2, space, task);
}

static void Reap(Handle space, Handle *task)
{
    CloseHandle(task);
    CHECK_ERR(DestroyHandle(space), ZUZU_OK);
}

static void TestDeaths(Handle port)
{
    FsdConn fs = {0};
    Handle image;
    size_t size;
    CHECK_ERR(ConnectFs(&fs, PAGE), ZUZU_OK);
    Err rc = ReadImageFile(&fs, SELF, &image, &size);
    CHECK_ERR(rc, ZUZU_OK);
    if (rc != ZUZU_OK)
        return;

    Handle space, task;
    uint32_t closed = g_closed;
    CHECK_ERR(SpawnSelf(image, size, "leave", &space, &task), ZUZU_OK);
    CHECK(WaitOnTask(task, WAIT_MS).status == ZUZU_OK);
    Reap(space, &task);
    CHECK(WaitFor(&g_closed, closed + 1));

    CHECK_ERR(SpawnSelf(image, size, "hang", &space, &task), ZUZU_OK);
    CHECK(WaitFor(&g_server.open, 1));
    Sleep(100);
    CHECK(g_closed == closed + 1);
    CHECK_ERR(KillTask(task), ZUZU_OK);
    Reap(space, &task);
    CHECK(WaitFor(&g_closed, closed + 2));
    CHECK(WaitFor(&g_server.open, 0));

    CHECK_ERR(SpawnSelf(image, size, "wait", &space, &task), ZUZU_OK);
    CHECK(Deferring());
    CHECK_ERR(KillTask(task), ZUZU_OK);
    Reap(space, &task);
    Sleep(50);
    CHECK_ERR(Simple(port, OP_WAKE), ERR_DEAD);

    CHECK_ERR(SpawnSelf(image, size, "name", &space, &task), ZUZU_OK);
    TaskWaitResult named = WaitOnTask(task, WAIT_MS);
    CHECK(named.status == ZUZU_OK && named.value == ZUZU_OK);
    Reap(space, &task);
    Handle found;
    CHECK_ERR(FindService(CHILD_NAME, TIMEOUT_POLL, &found), ERR_NOENT);
    CHECK_ERR(CreatePort(&found), ZUZU_OK);
    CHECK_ERR(RegisterService(CHILD_NAME, found), ZUZU_OK);
    CloseHandle(&image);
    DisconnectFs(&fs);
}

/* ---- files, through fsd ---- */

static void TestFiles(void)
{
    static const char kA[] = "/settings/msgtest.a", kB[] = "/settings/msgtest.b";
    static const char kDir[] = "/settings/msgtest.d";
    static const char kLong[] =
        "/settings/msgtest.d/a name that is much longer than the fifty-five "
        "characters a directory listing used to keep.txt";
    static uint8_t out[10000], in[sizeof(out)];
    for (uint32_t i = 0; i < sizeof(out); i++)
        out[i] = (uint8_t)(i * 7u + 3u);

    FsdConn fs = {0};
    uint32_t fd, n = 0;
    CHECK_ERR(DeleteFile(&fs, kA), ERR_NOTCONN);
    CHECK_ERR(ConnectFsWait(&fs, FSD_SHM_MIN, 2000), ZUZU_OK);
    (void)DeleteFile(&fs, kA);
    (void)DeleteFile(&fs, kB);

    CHECK_ERR(OpenFile(&fs, kA, FSD_MODE_WRITE | FSD_MODE_CREATE_ALWAYS, &fd), ZUZU_OK);
    for (uint32_t done = 0; done < sizeof(out); done += n)
        if (WriteFile(&fs, fd, out + done, sizeof(out) - done, &n) != ZUZU_OK || n == 0)
            break;
    CHECK_ERR(CloseFile(&fs, fd), ZUZU_OK);
    CHECK_ERR(CloseFile(&fs, fd), ERR_NOENT);
    CHECK_ERR(ReadFile(&fs, 1000, in, 1, &n), ERR_NOENT);

    CHECK_ERR(RenameFile(&fs, kA, kB), ZUZU_OK);
    FsdStat st;
    CHECK_ERR(GetFileStat(&fs, kA, &st), ERR_NOENT);
    CHECK_ERR(GetFileStat(&fs, kB, &st), ZUZU_OK);
    CHECK(st.size == sizeof(out) && st.type == FSD_TYPE_FILE);

    CHECK_ERR(OpenFile(&fs, kB, FSD_MODE_READ, &fd), ZUZU_OK);
    for (uint32_t done = 0; done < sizeof(in); done += n)
        if (ReadFile(&fs, fd, in + done, sizeof(in) - done, &n) != ZUZU_OK || n == 0)
            break;
    CHECK(memcmp(in, out, sizeof(out)) == 0);
    int64_t pos = 0;
    CHECK_ERR(SeekFile(&fs, fd, -10, FSD_SEEK_END, &pos), ZUZU_OK);
    CHECK(pos == (int64_t)sizeof(out) - 10);
    CHECK_ERR(GetOpenFileStat(&fs, fd, &st), ZUZU_OK);
    CHECK(st.size == sizeof(out));

    Shm obj;
    CHECK_ERR(CreateSharedMemory(&obj, 4096), ZUZU_OK);
    CHECK_ERR(ReadFileToMem(&fs, fd, obj.mem, 100, 4000, &n), ERR_BADARG);
    CHECK_ERR(ReadFileToMem(&fs, fd, obj.mem, 100, 64, &n), ZUZU_OK);
    CHECK(n == 10 && memcmp((uint8_t *)obj.ptr + 100, out + sizeof(out) - 10, 10) == 0);
    FreeSharedMemory(&obj);

    FsdDirEntry e[8];
    bool found = false;
    CHECK_ERR(ReadDirectory(&fs, "/settings", 0, e, 8, &n), ZUZU_OK);
    for (uint32_t i = 0; i < n; i++)
        found |= e[i].size == sizeof(out);
    CHECK(found || n == 8);

    char longest[FSD_PATH_MAX + 1];
    memset(longest, 'a', sizeof(longest));
    longest[FSD_PATH_MAX] = '\0';
    CHECK_ERR(GetFileStat(&fs, longest, &st), ERR_OVERFLOW);
    FsdRequest bad = {.op = FSD_STAT, .len = 0};
    CHECK_ERR(CallService(fs.conn.port, &bad, sizeof(bad), NULL, 0), ERR_BADARG);
    bad.len = fs.size + 1;
    CHECK_ERR(CallService(fs.conn.port, &bad, sizeof(bad), NULL, 0), ERR_BADARG);

    DisconnectFs(&fs); /* leaves the file open: fsd has to close it */
    CHECK_ERR(ConnectFs(&fs, FSD_SHM_MIN), ZUZU_OK);
    CHECK_ERR(DeleteFile(&fs, kB), ZUZU_OK);

    uint32_t reader, other;
    FsdConn peer = {0};
    CHECK_ERR(ConnectFs(&peer, FSD_SHM_MIN), ZUZU_OK);
    CHECK_ERR(OpenFile(&fs, kA, FSD_MODE_WRITE | FSD_MODE_CREATE_ALWAYS, &fd), ZUZU_OK);
    CHECK_ERR(WriteFile(&fs, fd, out, 100, &n), ZUZU_OK);
    CHECK_ERR(GetFileStat(&peer, kA, &st), ZUZU_OK);
    CHECK(st.size == 0);
    CHECK_ERR(SyncFile(&fs, fd), ZUZU_OK);
    CHECK_ERR(SyncFile(&fs, 1000), ERR_NOENT);
    CHECK_ERR(GetFileStat(&peer, kA, &st), ZUZU_OK);
    CHECK(st.size == 100);
    CHECK_ERR(OpenFile(&peer, kA, FSD_MODE_WRITE | FSD_MODE_OPEN_APPEND, &other), ERR_BUSY);
    CHECK_ERR(OpenFile(&peer, "/SETTINGS/MSGTEST.A", FSD_MODE_WRITE, &other), ERR_BUSY);
    CHECK_ERR(OpenFile(&peer, kA, FSD_MODE_READ, &reader), ZUZU_OK);
    CHECK_ERR(CloseFile(&fs, fd), ZUZU_OK);
    CHECK_ERR(OpenFile(&fs, kA, FSD_MODE_WRITE | FSD_MODE_CREATE_ALWAYS, &fd), ERR_BUSY);
    CHECK_ERR(DeleteFile(&fs, kA), ERR_BUSY);
    CHECK_ERR(RenameFile(&fs, kA, kB), ERR_BUSY);
    CHECK_ERR(OpenFile(&fs, kA, FSD_MODE_WRITE | FSD_MODE_OPEN_APPEND, &fd), ZUZU_OK);
    CHECK_ERR(CloseFile(&fs, fd), ZUZU_OK);
    CHECK_ERR(OpenFile(&fs, kB, FSD_MODE_WRITE | FSD_MODE_CREATE_ALWAYS, &fd), ZUZU_OK);
    CHECK_ERR(CloseFile(&fs, fd), ZUZU_OK);
    CHECK_ERR(DeleteFile(&fs, kB), ZUZU_OK);
    DisconnectFs(&peer);
    CHECK_ERR(DeleteFile(&fs, kA), ZUZU_OK);

    (void)DeleteFile(&fs, kLong);
    (void)DeleteFile(&fs, kDir);
    CHECK_ERR(MakeDirectory(&fs, kDir), ZUZU_OK);
    CHECK_ERR(MakeDirectory(&fs, kDir), ERR_DUPLICATE);
    CHECK_ERR(MakeDirectory(&fs, "/settings/none/below"), ERR_NOENT);
    CHECK_ERR(GetFileStat(&fs, kDir, &st), ZUZU_OK);
    CHECK(st.type == FSD_TYPE_DIR);
    CHECK_ERR(OpenFile(&fs, kLong, FSD_MODE_WRITE | FSD_MODE_CREATE_NEW, &fd), ZUZU_OK);
    CHECK_ERR(CloseFile(&fs, fd), ZUZU_OK);
    CHECK_ERR(ReadDirectory(&fs, kDir, 0, e, 8, &n), ZUZU_OK);
    CHECK(n == 1 && strcmp(e[0].name, kLong + sizeof(kDir)) == 0);
    CHECK_ERR(DeleteFile(&fs, kDir), ERR_NOPERM);
    CHECK_ERR(DeleteFile(&fs, kLong), ZUZU_OK);
    CHECK_ERR(DeleteFile(&fs, kDir), ZUZU_OK);

    for (uint32_t i = 0; i < 100; i++) {
        FsdConn many = {0};
        if (ConnectFs(&many, FSD_SHM_MIN) != ZUZU_OK ||
            OpenFile(&many, "/README.md", FSD_MODE_READ, NULL) != ZUZU_OK) {
            CHECK(!"fsd ran out of sessions or files");
            break;
        }
        DisconnectFs(&many);
    }
    DisconnectFs(&fs);
}

/* ---- a device: the PL031 clock ---- */

enum { RTC_DR = 0, RTC_MR = 1, RTC_IMSC = 4, RTC_ICR = 7, RTC_ID0 = 0xFE0 / 4 };

static void OnAlarm(Device *dev, void *ctx)
{
    volatile uint32_t *regs = dev->regs;
    regs[RTC_IMSC] = 0;
    regs[RTC_ICR] = 1;
    ++*(uint32_t *)ctx;
}

static void SetAlarm(Device *dev)
{
    volatile uint32_t *regs = dev->regs;
    regs[RTC_ICR] = 1;
    regs[RTC_MR] = regs[RTC_DR] + 1;
    regs[RTC_IMSC] = 1;
}

static void TestNames(void)
{
    static const char kName[] = "/svc/msgtest-name";
    Handle port, found;
    CHECK_ERR(CreatePort(&port), ZUZU_OK);
    CHECK_ERR(FindService(kName, TIMEOUT_POLL, &found), ERR_NOENT);
    CHECK_ERR(RegisterService(kName, port), ZUZU_OK);
    CHECK_ERR(RegisterService(kName, port), ERR_DUPLICATE);
    for (uint32_t i = 0; i < LEAK_ROUNDS; i++) {
        if (FindService(kName, TIMEOUT_POLL, &found) != ZUZU_OK)
            break;
        CloseHandle(&found);
        if (RegisterService(kName, port) != ERR_DUPLICATE)
            break;
    }
    CHECK_ERR(FindService(kName, TIMEOUT_POLL, &found), ZUZU_OK);
    CloseHandle(&found);

    NameRequest req = {.op = NAME_FIND};
    CHECK_ERR(CallService(NAME_PORT, &req, sizeof(req), NULL, 0), ERR_BADARG);
    memset(req.name, 'x', sizeof(req.name));
    CHECK_ERR(CallService(NAME_PORT, &req, sizeof(req), NULL, 0), ERR_BADARG);
    CHECK_ERR(CallService(NAME_PORT, &req, 8, NULL, 0), ERR_BADARG);
    CHECK_ERR(Simple(NAME_PORT, PROTO_OP(PROTO_NAME, 99)), ERR_NOSYS);
    req = (NameRequest){.op = NAME_REGISTER, .name = "/svc/nothing"};
    CHECK_ERR(CallService(NAME_PORT, &req, sizeof(req), NULL, 0), ERR_BADARG);

    CHECK_ERR(FindService(DEVICE_SERVICE, TIMEOUT_POLL, &port), ZUZU_OK);
    DeviceGetRequest get = {.op = DEVICE_GET};
    CHECK_ERR(CallService(port, &get, sizeof(get), NULL, 0), ERR_BADARG);
    get.count = DEVICE_COMPAT_MAX + 1;
    CHECK_ERR(CallService(port, &get, sizeof(get), NULL, 0), ERR_BADARG);
    CHECK_ERR(Simple(port, PROTO_OP(PROTO_DEVICE, 99)), ERR_NOSYS);
    CloseHandle(&port);
}

static void TestDevice(void)
{
    static const char *const kNone[] = {"nobody,nothing"};
    static const char *const kRtc[] = {"arm,pl031"};
    Device dev, second;
    CHECK_ERR(OpenDevice(&dev, kNone, 1), ERR_NOENT);
    Err rc = OpenDevice(&dev, kRtc, 1);
    if (rc == ERR_NOENT) {
        printf("no PL031 here, device checks skipped\n");
        return;
    }
    CHECK_ERR(rc, ZUZU_OK);
    if (rc != ZUZU_OK)
        return;
    CHECK_ERR(OpenNthDevice(&second, kRtc, 1, 9), ERR_NOENT);
    CHECK(((volatile uint32_t *)dev.regs)[RTC_ID0] == 0x31);
    for (uint32_t i = 0; i < LEAK_ROUNDS; i++) {
        rc = OpenDevice(&second, kRtc, 1);
        if (rc != ZUZU_OK)
            break;
        UnmapMem((void *)(uintptr_t)second.regs);
        CloseHandle(&second.handle);
    }
    CHECK_ERR(rc, ZUZU_OK);

    Loop loop;
    uint32_t alarms = 0;
    CHECK_ERR(InitLoop(&loop), ZUZU_OK);
    CHECK_ERR(SetDeviceIrqHandler(&dev, &loop, OnAlarm, &alarms), ZUZU_OK);
    for (uint32_t i = 1; i <= 2; i++) {
        SetAlarm(&dev);
        CHECK_ERR(StepLoop(&loop, WAIT_MS), ZUZU_OK);
        CHECK(alarms == i);
    }

    DmaBuf buf;
    CHECK_ERR(CreateDmaBuffer(&buf, &dev, PAGE + 1, DMA_BIDIRECTIONAL, true), ZUZU_OK);
    CHECK(buf.shm.size == 2 * PAGE && buf.bus != 0);
    CHECK_ERR(SyncDmaBufferToDevice(&buf, 0, buf.shm.size), ZUZU_OK);
    CHECK_ERR(SyncDmaBufferToCpu(&buf, PAGE, PAGE), ZUZU_OK);
    CHECK_ERR(SyncDmaBufferToCpu(&buf, PAGE, 2 * PAGE), ERR_BADARG);
    FreeDmaBuffer(&buf);
    FreeDmaBuffer(&buf);
    CHECK_ERR(CreateDmaBuffer(&buf, &dev, PAGE, DMA_FROM_DEVICE, false), ZUZU_OK);
    FreeDmaBuffer(&buf);
}

int main(int argc, char **argv)
{
    if (argc > 1)
        return Child(argv[1]);

    if (CreateEvent(&g_event) != ZUZU_OK || SpawnDetachedZTask(Serve, NULL, 0) != ZUZU_OK) {
        printf("msgtest: FAILED to start\n");
        return 1;
    }
    Handle port;
    CHECK_ERR(FindService(NAME, WAIT_MS, &port), ZUZU_OK);
    Loop loop;
    Server twin;
    CHECK_ERR(InitLoop(&loop), ZUZU_OK);
    CHECK_ERR(StartServer(&twin, &loop, &kSpec), ERR_DUPLICATE);

    static const struct {
        const char *name;
        void (*fn)(Handle port);
    } kTests[] = {{"ops", TestOps},
                  {"handles", TestHandles},
                  {"deferred", TestDefer},
                  {"sessions", TestSessions},
                  {"deaths", TestDeaths}};
    TestLoop();
    for (uint32_t i = 0; i < sizeof(kTests) / sizeof(kTests[0]); i++) {
        printf("%s\n", kTests[i].name);
        kTests[i].fn(port);
    }
    printf("bells\n");
    TestBells();
    printf("files\n");
    TestFiles();
    printf("names\n");
    TestNames();
    printf("device\n");
    TestDevice();

    printf("msgtest: %s (%d checks, %d failed)\n", g_failed ? "FAILED" : "PASSED", g_checks,
           g_failed);
    return g_failed ? 1 : 0;
}
