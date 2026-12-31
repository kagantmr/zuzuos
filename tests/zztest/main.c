/* zztest - Prowl syscall ABI regression suite.
 *
 * Exercises each of the 13 Prowl syscalls through include/zuzu/zuzu.h: the
 * success paths and the documented error cases. Results go to the kernel
 * console via UserspaceDebugLog (DEBUG builds only); the exit status is the
 * number of failed checks.
 *
 * Same-space worker threads play the IPC/event peers. Anything that needs a
 * second address space (faults, space lifecycle, InjectMemObj) injects a few
 * hand-assembled ARM words into a kitten Space, so the suite needs neither
 * the initrd nor a second binary. A faulting kitten makes the kernel print
 * an "Oops!" register dump: that is expected.
 *
 * Not covered (no way to reach it from an ordinary Space): device MemObjects
 * (MapMem/BindIrq/RearmIrq on a real device), BindMemMgmt delivery, and
 * marker stamping from a non-owner Space.
 */
/* zztest reports through UserspaceDebugLog, which is off by default. */
#define UDBG_ENABLED 1

#include <msg/client.h>
#include <zuzu/arch/svc.h>
#include <bitmap.h>
#include <driver/device.h>
#include <log/client.h>
#include <util/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>
#include <ztask/primitives.h>
#include <zuzu/msg.h>
#include <zuzu/pipe.h>
#include <zuzu/tls.h>
#include <zuzu/err.h>
#include <zuzu/syspage.h>
#include <zuzu/uptime.h>
#include <util/udbg.h>
#include <zuzu/user_layout.h>
#include <zuzu/zuzu.h>

#define WORKER_STACK (16 * 1024)
#define MAX_WORKERS 16
#define JOIN_TIMEOUT_MS 3000
#define PORT_HELD_SLOTS_TEST 64
#define INVALID_VERB 0x7F
/* MAX_OBSERVERS in kernel/ipc/observer_types.h: bindings one object accepts. */
#define OBSERVER_LIMIT 16

/* HandleType is kernel-private (kernel/space/handle.h); QUERY_TYPE returns
 * these raw values. */
enum { ZH_PORT = 1, ZH_MEM, ZH_EVENT, ZH_TASK, ZH_SPACE };

/* The slot index in the low bits of a handle value (kernel/space/handle.h). */
#define HANDLE_INDEX_OF(h) ((int32_t)((uint32_t)(h) & 0x3FFu))

/* ---------------- harness ---------------- */

#define MAX_SECTIONS 64
typedef struct {
    const char *name;
    int pass;
    int fail;
} Section;

static Section g_sections[MAX_SECTIONS];
static int g_cur = -1;
static bool g_verbose = true;

static uint32_t PagesFree(void);
static void SleepAndSettle(void);

/* MapMem/MapAnonMem return a pointer; an Err comes back as a small negative one. */
#define PtrErr(p) ((Err)(intptr_t)(p))
static uint32_t g_section_pages;

static void EndSection(void)
{
    if (g_cur < 0)
        return;
    SleepAndSettle();
    int32_t delta = (int32_t)g_section_pages - (int32_t)PagesFree();
    if (delta != 0)
        UserspaceDebugLog("zztest: note: section '%s' changed free pages by %d",
                          g_sections[g_cur].name, -delta);
}

static void BeginSection(const char *name)
{
    EndSection();
    g_section_pages = PagesFree();
    g_cur++;
    g_sections[g_cur] = (Section){.name = name};
    UserspaceDebugLog("zztest: --- %s ---", name);
}

static void Check(bool cond, const char *msg)
{
    if (cond) {
        g_sections[g_cur].pass++;
        if (g_verbose)
            UserspaceDebugLog("zztest: ok:   %s", msg);
    } else {
        g_sections[g_cur].fail++;
        UserspaceDebugLog("zztest: FAIL: %s", msg);
    }
}

static void CheckEq(int32_t got, int32_t want, const char *msg)
{
    if (got == want) {
        g_sections[g_cur].pass++;
        if (g_verbose)
            UserspaceDebugLog("zztest: ok:   %s", msg);
    } else {
        g_sections[g_cur].fail++;
        UserspaceDebugLog("zztest: FAIL: %s (got %d, want %d)", msg, got, want);
    }
}

static uint32_t PagesFree(void) { return ((const Syspage *)SYSPAGE)->mem_free_kb / 4; }

static size_t PagesMoreThanRam(void) { return (((const Syspage *)SYSPAGE)->mem_total_kb / 4) + 1; }

static uint64_t NowMs(void) { return GetUptimeMs(); }

static uint64_t TickMs(void) { return 1; }

static uint32_t LbxPending(void) { return ((const volatile Syspage *)SYSPAGE)->lbx_pending; }

static void SleepAndSettle(void)
{
    Sleep(100);
    for (int i = 0; i < 200 && LbxPending() != 0; i++)
        Sleep(1);
}

/* ---------------- worker threads (same Space) ---------------- */

typedef int32_t (*WorkerFn)(void *);

typedef struct {
    WorkerFn fn;
    void *arg;
    uint8_t *stack;
    Handle task;
    bool used;
} Worker;

static Worker g_workers[MAX_WORKERS];

static void WorkerEntry(Worker *w) { Quit(w->fn(w->arg)); }

static Worker *WorkerStartAt(WorkerFn fn, void *arg, int priority)
{
    Worker *w = NULL;
    for (int i = 0; i < MAX_WORKERS; i++) {
        if (!g_workers[i].used) {
            w = &g_workers[i];
            break;
        }
    }
    if (!w)
        return NULL;

    uint8_t *stack = MapAnonMem(WORKER_STACK, 0, PROT_RW);
    if (IsErrPtr(stack))
        return NULL;
    Handle task = CreateTask(-1);
    if (task < 0) {
        UnmapMem(stack);
        return NULL;
    }
    if (priority >= 0 && SetTaskPriority(task, (uint32_t)priority) != ZUZU_OK) {
        SysCloseHandle(task);
        UnmapMem(stack);
        return NULL;
    }
    *w = (Worker){.fn = fn, .arg = arg, .stack = stack, .task = task, .used = true};
    if (StartTask(task, (void *)WorkerEntry, stack + WORKER_STACK, (Register)(VirtAddr)w, 0) !=
        ZUZU_OK) {
        SysCloseHandle(task);
        UnmapMem(stack);
        w->used = false;
        return NULL;
    }
    return w;
}

static Worker *WorkerStart(WorkerFn fn, void *arg) { return WorkerStartAt(fn, arg, -1); }

/* Waits for the worker to exit, kills it if it does not, and releases its
 * stack and handle. Returns its exit status, or an Err if it never exited. */
static int32_t WorkerJoin(Worker *w)
{
    TaskWaitResult tw = FormatToTaskWait(WaitOn(w->task, JOIN_TIMEOUT_MS));
    int32_t result = tw.status == ZUZU_OK ? tw.value : tw.status;
    if (tw.status != ZUZU_OK)
        KillTask(w->task);
    SysCloseHandle(w->task);
    UnmapMem(w->stack);
    w->used = false;
    return result;
}

/* ---------------- kitten Spaces from raw ARM code ---------------- */

#ifdef __aarch64__
/* One syscall in raw AArch64 code: svc #n */
#define SYS(n) (0xD4000001u | ((uint32_t)(n) << 5))
#else
/* One syscall in raw ARM code: mov r12, #n; svc #ARCH_SVC_MAGIC */
#define SYS(n) (0xE3A0C000u | (uint32_t)(n)), (0xEF000000u | ARCH_SVC_MAGIC)
#endif

#ifdef __aarch64__
static const uint32_t kCodeLoop[] = {0x14000000};
static const uint32_t kCodeQuit42[] = {0xD2800540, SYS(SVC_QUIT)};
static const uint32_t kFnRet42[] = {0x52800540, 0xD65F03C0}; /* mov w0,#42; ret */
static const uint32_t kFnRet7[] = {0x528000E0, 0xD65F03C0};  /* mov w0,#7; ret */
static const uint32_t kCodeFaultData[] = {0xD2800000, 0xF9400001};
static const uint32_t kCodeFaultPrefetch[] = {0xD2800000, 0xD61F0000};
static const uint32_t kCodeFaultUndef[] = {0x00000000};
static const uint32_t kCodeReadSyspage[] = {0xD2820001, 0xB9400020, SYS(SVC_QUIT)};
static const uint32_t kCodeReadBootInfo[] = {0xD2840001, 0xB9400020, SYS(SVC_QUIT)};
static const uint32_t kCodeReadKernel[] = {0xD2FFFFE1, 0xB9400020, SYS(SVC_QUIT)};
static const uint32_t kCodeWriteCode[] = {0xD2A00021, 0xB9000020, SYS(SVC_QUIT)};
static const uint32_t kCodeExecData[] = {0xD2A80001, 0xD61F0020};
static const uint32_t kCodeStack[] = {0xD2800122, 0xF81F03E2, 0xF85F03E0, SYS(SVC_QUIT)};
static const uint32_t kCodeYieldLoop[] = {0xD2800C84, SYS(SVC_YIELD), 0xF1000484, 0x54FFFFC1, 0xD28000A0, SYS(SVC_QUIT)};
static const uint32_t kCodeSleepQuit[] = {0xD2800280, SYS(SVC_SLEEP), 0xD28000C0, SYS(SVC_QUIT)};
#else
static const uint32_t kCodeLoop[] = {0xEAFFFFFE};                      /* b . */
static const uint32_t kCodeQuit42[] = {0xE3A0002A, SYS(SVC_QUIT)};        /* mov r0,#42; svc QUIT */
static const uint32_t kFnRet42[] = {0xE3A0002A, 0xE12FFF1E};           /* mov r0,#42; bx lr */
static const uint32_t kFnRet7[] = {0xE3A00007, 0xE12FFF1E};            /* mov r0,#7; bx lr */
static const uint32_t kCodeFaultData[] = {0xE3A00000, 0xE5901000};     /* mov r0,#0; ldr r1,[r0] */
static const uint32_t kCodeFaultPrefetch[] = {0xE3A00000, 0xE12FFF10}; /* mov r0,#0; bx r0 */
static const uint32_t kCodeFaultUndef[] = {0xE7F000F0};                /* udf */
static const uint32_t kCodeReadSyspage[] = {0xE3A01A01, 0xE5910000,
                                            SYS(SVC_QUIT)}; /* mov r1,#0x1000; ldr r0,[r1]; svc QUIT */
static const uint32_t kCodeReadBootInfo[] = {0xE3A01A02, 0xE5910000,
                                             SYS(SVC_QUIT)}; /* mov r1,#0x2000; ldr r0,[r1]; ... */
static const uint32_t kCodeReadKernel[] = {0xE3A01103, 0xE5910000,
                                           SYS(SVC_QUIT)}; /* mov r1,#0xC0000000; ldr r0,[r1] */
static const uint32_t kCodeWriteCode[] = {0xE3A01801, 0xE5810000,
                                          SYS(SVC_QUIT)}; /* mov r1,#0x10000; str r0,[r1] (RX page) */
static const uint32_t kCodeExecData[] = {0xE3A01101,
                                         0xE12FFF11}; /* mov r1,#0x40000000; bx r1 (RW, no exec) */
static const uint32_t kCodeStack[] = {
    0xE3A02009, 0xE50D2008, 0xE51D0008,
    SYS(SVC_QUIT)}; /* mov r2,#9; str r2,[sp,#-8]; ldr r0,[sp,#-8]; QUIT */
static const uint32_t kCodeYieldLoop[] = {0xE3A04064, SYS(SVC_YIELD), 0xE2544001, 0x1AFFFFFB,
                                          0xE3A00005, SYS(SVC_QUIT)}; /* 100x YIELD, QUIT 5 */
static const uint32_t kCodeSleepQuit[] = {0xE3A00014, SYS(SVC_SLEEP), 0xE3A00006,
                                          SYS(SVC_QUIT)}; /* SLEEP 20; QUIT 6 */
#endif
/* ldr r1,[r0] (r0 comes in as the start argument); mov r0,#7; svc QUIT */
#ifdef __aarch64__
static const uint32_t kCodeLoadThenQuit7[] = {0xB9400001, 0xD28000E0, SYS(SVC_QUIT)};
#else
static const uint32_t kCodeLoadThenQuit7[] = {0xE5901000, 0xE3A00007, SYS(SVC_QUIT)};
#endif
/* r0 = a space handle (start argument); quit with ManageHandle(r0, CLOSE / DESTROY) */
#ifdef __aarch64__
static const uint32_t kCodeCloseHandle[] = {0xD2800041, SYS(SVC_MANAGEHANDLE), SYS(SVC_QUIT)};
static const uint32_t kCodeDestroyHandle[] = {0xD2800081, SYS(SVC_MANAGEHANDLE), SYS(SVC_QUIT)};
static const uint32_t kCodeCount[] = {0x91000484, 0x17FFFFFF};
static const uint32_t kCodeLoopThenQuit9[] = {0x14000000, 0xD2800120, SYS(SVC_QUIT)};
#else
static const uint32_t kCodeCloseHandle[] = {0xE3A01002, SYS(SVC_MANAGEHANDLE), SYS(SVC_QUIT)};
static const uint32_t kCodeDestroyHandle[] = {0xE3A01004, SYS(SVC_MANAGEHANDLE), SYS(SVC_QUIT)};
static const uint32_t kCodeCount[] = {0xE2844001, 0xEAFFFFFD}; /* 1: add r4,r4,#1; b 1b */
static const uint32_t kCodeLoopThenQuit9[] = {0xEAFFFFFE, 0xE3A00009, SYS(SVC_QUIT)};
#endif
/* r0 = an event handle; r1 = INFINITE; WaitOn(r0); quit with the bits it returned */
#ifdef __aarch64__
static const uint32_t kCodeWaitQuitBits[] = {0x92800001, SYS(SVC_WAITON), 0xAA0103E0, SYS(SVC_QUIT)};
#else
static const uint32_t kCodeWaitQuitBits[] = {0xE3E01000, SYS(SVC_WAITON), 0xE1A00001, SYS(SVC_QUIT)};
#endif

#ifdef __aarch64__
/* PSTATE.M[4:0]: EL0t; EL1h with DAIF masked as the privileged value SetRegs must refuse */
#define USER_MODE 0x00u
#define PRIV_FLAGS (0xF0000000u | 0x3C0u | 0x05u)
#else
/* CPSR.M[4:0]: USR; SVC with IRQ/FIQ masked as the privileged value SetRegs must refuse */
#define USER_MODE 0x10u
#define PRIV_FLAGS (0xF0000000u | 0xC0u | 0x13u)
#endif

static uint8_t g_code_page[4096] __attribute__((aligned(4096)));

typedef struct {
    Handle space;
    Handle task;
} Kitten;

#define KITTEN_DATA_VA 0x40000000u

/* Creates a Space, injects `code` at USER_ELF_BASE (plus a zeroed read-write
 * page at KITTEN_DATA_VA if `with_data`) and a (frozen) Task. */
static Err KittenCreateEx(Kitten *k, const uint32_t *code, size_t bytes, bool with_data)
{
    k->space = CreateSpace("zz-kitten");
    k->task = -1;
    if (k->space < 0)
        return (Err)k->space;
    memset(g_code_page, 0, sizeof(g_code_page));
    memcpy(g_code_page, code, bytes);
    Err rc = ZUZU_OK;
    if (with_data)
        rc = InjectMemObj(k->space, HANDLE_ANON, KITTEN_DATA_VA, 0, 4096, PROT_RW);
    if (rc == ZUZU_OK)
        rc = InjectMemBytes(k->space, USER_ELF_BASE, g_code_page, sizeof(g_code_page),
                            PROT_READ | PROT_EXEC);
    if (rc != ZUZU_OK) {
        DestroyHandle(k->space);
        return rc;
    }
    k->task = CreateTask(k->space);
    if (k->task < 0) {
        DestroyHandle(k->space);
        return (Err)k->task;
    }
    return ZUZU_OK;
}

static Err KittenCreate(Kitten *k, const uint32_t *code, size_t bytes)
{
    return KittenCreateEx(k, code, bytes, false);
}

static Err KittenStart(Kitten *k, Register r0, Register r1)
{
    return StartTask(k->task, (void *)USER_ELF_BASE, (void *)USR_SP, r0, r1);
}

static void KittenFree(Kitten *k)
{
    if (k->space >= 0)
        DestroyHandle(k->space); /* tears the Space down, killing its tasks */
    if (k->task >= 0)
        SysCloseHandle(k->task);
    k->space = k->task = -1;
}

/* ---------------- 1. svc basics ---------------- */

static void TestBitmap(void)
{
    BeginSection("bitmap");

    enum { W = BITMAP_WORD_BITS, NBITS = (2 * BITMAP_WORD_BITS) + 5 };
    BitmapWord bm[BITMAP_WORDS(NBITS)];

    BitmapZero(bm, NBITS);
    CheckEq((int32_t)BitmapFindFirstZero(bm, NBITS), 0, "empty map: first zero is 0");
    CheckEq((int32_t)BitmapNextSet(bm, NBITS, 0), NBITS, "empty map: no set bit");
    CheckEq((int32_t)BitmapFindClearRun(bm, NBITS, NBITS, 1, 0), 0, "empty map: whole-map run at 0");

    BitmapSet(bm, W + 1);
    Check(BitmapTest(bm, W + 1) && !BitmapTest(bm, W), "set bit in the second word reads back");
    CheckEq((int32_t)BitmapNextSet(bm, NBITS, 0), W + 1, "next set finds a bit across a word");
    CheckEq((int32_t)BitmapNextSet(bm, NBITS, W + 2), NBITS, "next set past the only bit -> nbits");
    BitmapClr(bm, W + 1);
    Check(!BitmapTest(bm, W + 1), "cleared bit reads back clear");

    BitmapSetRange(bm, 0, NBITS);
    CheckEq((int32_t)BitmapFindFirstZero(bm, NBITS), NBITS, "full map: first zero -> nbits");
    CheckEq((int32_t)BitmapNextZero(bm, NBITS, 3), NBITS, "full map: next zero -> nbits");
    CheckEq((int32_t)BitmapFindClearRun(bm, NBITS, 1, 1, 0), NBITS,
            "full map: clear tail bits past nbits are not used");

    BitmapClrRange(bm, W - 3, 6);
    CheckEq((int32_t)BitmapFindFirstZero(bm, NBITS), W - 3, "first zero after clearing a range");
    CheckEq((int32_t)BitmapNextSet(bm, NBITS, W - 3), W + 3, "next set ends the cleared range");
    CheckEq((int32_t)BitmapFindClearRun(bm, NBITS, 6, 1, 0), W - 3, "run across a word boundary");
    CheckEq((int32_t)BitmapFindClearRun(bm, NBITS, 7, 1, 0), NBITS, "run one too long -> nbits");
    CheckEq((int32_t)BitmapFindClearRun(bm, NBITS, 3, 4, 0), W, "aligned run skips an unaligned start");
    CheckEq((int32_t)BitmapFindClearRun(bm, NBITS, 4, 4, 0), NBITS, "aligned run that does not fit -> nbits");
    CheckEq((int32_t)BitmapFindClearRun(bm, NBITS, 6, 4, 3), W - 3, "phase shifts the alignment");
    BitmapSetRange(bm, W - 3, 6);

    BitmapClrRange(bm, NBITS - 2, 2);
    CheckEq((int32_t)BitmapFindClearRun(bm, NBITS, 2, 1, 0), NBITS - 2, "run ending at nbits");
    CheckEq((int32_t)BitmapFindClearRun(bm, NBITS, 3, 1, 0), NBITS, "run past nbits -> nbits");

    BitmapZero(bm, NBITS);
    CheckEq((int32_t)BitmapFindClearRun(bm, NBITS, NBITS + 1, 1, 0), NBITS, "run longer than map -> nbits");
    CheckEq((int32_t)BitmapFindClearRun(bm, NBITS, 0, 1, 0), NBITS, "zero-length run -> nbits");
    CheckEq((int32_t)BitmapFindClearRun(bm, NBITS, 1, 3, 0), NBITS, "non-power-of-two align -> nbits");
}

static void TestBasics(void)
{
    BeginSection("svc basics");

    CheckEq(ArchInvokeSvc(SVC_YIELD, 0, 0, 0, 0), ZUZU_OK, "Yield returns OK");

    /* Best of three: other kittens may still be starting up and can steal a
     * slice from any single sample, but not from all of them. */
    uint64_t best = UINT64_MAX;
    Err sleep_rc = ZUZU_OK;
    for (int i = 0; i < 3; i++) {
        uint64_t t0 = NowMs();
        sleep_rc |= Sleep(50);
        uint64_t dt = NowMs() - t0;
        if (dt < best)
            best = dt;
    }
    CheckEq(sleep_rc, ZUZU_OK, "Sleep(50) returns OK");
    if (!(best + TickMs() >= 50 && best <= 50 + 2 * TickMs()))
        UserspaceDebugLog("zztest: best Sleep(50) took %u ms (tick = %u ms)", (unsigned)best,
                          (unsigned)TickMs());
    Check(best + TickMs() >= 50 && best <= 50 + 2 * TickMs(),
          "Sleep(50) sleeps 50ms (within a tick below, two ticks above)");
    CheckEq(Sleep(0), ZUZU_OK, "Sleep(0) returns OK");

    CheckEq(ArchInvokeSvc(SVC_TOTAL_COUNT, 0, 0, 0, 0), ERR_NOSYS,
            "svc number == SVC_TOTAL_COUNT -> NOSYS");
    CheckEq(ArchInvokeSvc(0xFF, 0, 0, 0, 0), ERR_NOSYS, "svc number 0xFF -> NOSYS");
    CheckEq(ArchInvokeSvc(0x100 | SVC_YIELD, 0, 0, 0, 0), ERR_NOSYS,
            "svc number 0x101 is not truncated to YIELD -> NOSYS");
#ifdef DEBUG
    CheckEq(ArchInvokeSvc(SVC_LOG, 0, 8, 0, 0), ERR_BADPTR, "Log(NULL, 8) -> BADPTR");
    CheckEq(ArchInvokeSvc(SVC_LOG, (Register) "x", 0, 0, 0), ERR_BADPTR, "Log(ptr, 0) -> BADPTR");
    CheckEq(ArchInvokeSvc(SVC_LOG, (Register)0xC0000000u, 8, 0, 0), ERR_BADPTR,
            "Log(kernel ptr) -> BADPTR");
#endif

    const Syspage *sp = (const Syspage *)SYSPAGE;
    CheckEq((int32_t)sp->magic, (int32_t)0x50050CA7, "syspage magic");
    Check(sp->counter_freq > 0, "syspage counter_freq is set");
    Check(sp->mem_total_kb > 0 && sp->mem_free_kb <= sp->mem_total_kb,
          "syspage memory totals are sane");
    uint64_t u0 = GetUptimeMs();
    Sleep(20);
    Check(GetUptimeMs() >= u0 + 20, "uptime advances across a 20 ms sleep");
    uint64_t us0 = GetUptimeUs();
    uint32_t spins = 0;
    while (GetUptimeUs() == us0 && spins < 1000000u)
        spins++;
    Check(GetUptimeUs() != us0, "uptime is live without a timer interrupt");
    CheckEq(UnmapMem((void *)USER_BOOTINFO_VA), ERR_NOENT,
            "BootInfo page is not mapped into ordinary Spaces");
    CheckEq(UnmapMem((void *)USER_SYSPAGE_VA), ERR_NOPERM, "syspage region is pinned");
}

/* ---------------- 2. handles ---------------- */

static void TestHandles(void)
{
    BeginSection("handles");

    CheckEq(SysCloseHandle(-1), ERR_BADHANDLE, "Close(-1) -> BADHANDLE");
    CheckEq(SysCloseHandle(5000), ERR_BADHANDLE, "Close(out of range) -> BADHANDLE");
    CheckEq(QueryHandle(-1, QUERY_TYPE).r0, ERR_BADHANDLE, "Query(-1) -> BADHANDLE");

    Handle ev = SysCreateEvent();
    Handle port = SysCreatePort();
    Handle mem = CreateMem(1, 0);
    Check(ev >= 0 && port >= 0 && mem >= 0, "SysCreateEvent/Port/Mem succeed");
    Check(ev != port && port != mem, "distinct handles");

    SvcResult q = QueryHandle(ev, QUERY_TYPE);
    CheckEq(q.r0, ZUZU_OK, "Query(type) OK");
    CheckEq(q.r1, ZH_EVENT, "event handle reports type EVENT");
    CheckEq(QueryHandle(port, QUERY_TYPE).r1, ZH_PORT, "port handle reports type PORT");
    CheckEq(QueryHandle(mem, QUERY_TYPE).r1, ZH_MEM, "mem handle reports type MEM");
    CheckEq(QueryHandle(ev, QUERY_PERMS).r1, PERM_ALL, "fresh handle has PERM_ALL");
    CheckEq(QueryHandle(ev, QUERY_MARKER).r1, MARKER_NONE, "fresh handle has no marker");
    CheckEq(QueryHandle(ev, (QueryWhat)INVALID_VERB).r0, ERR_BADARG,
            "Query(invalid what) -> BADARG");
    CheckEq(QueryHandle(ev, QUERY_STATUS).r0, ERR_BADTYPE, "Query(status) on an event -> BADTYPE");

    CheckEq(ArchInvokeSvc(SVC_MANAGEHANDLE, ev, INVALID_VERB, 0, 0), ERR_BADARG,
            "invalid ManageHandle verb -> BADARG");
    CheckEq(ArchInvokeSvc(SVC_MANAGEHANDLE, ev, MNGHNDL_IRQ_REARM, 0, 0), ERR_BADTYPE,
            "RearmIrq on a non-device -> BADTYPE");

    /* Duplicate masks permissions; it can only narrow. */
    SvcResult dup = SysDuplicateHandle(ev, PERM_SEND | PERM_WAIT, MARKER_NONE);
    CheckEq(dup.r0, ZUZU_OK, "Duplicate OK");
    CheckEq(QueryHandle((Handle)dup.r1, QUERY_PERMS).r1, PERM_SEND | PERM_WAIT,
            "dup carries the requested perms");
    SvcResult dup2 = SysDuplicateHandle((Handle)dup.r1, PERM_ALL, MARKER_NONE);
    CheckEq(QueryHandle((Handle)dup2.r1, QUERY_PERMS).r1, PERM_SEND | PERM_WAIT,
            "dup of a dup cannot widen perms");
    CheckEq(RestrictHandle((Handle)dup2.r1, PERM_WAIT), ZUZU_OK, "Restrict OK");
    CheckEq(QueryHandle((Handle)dup2.r1, QUERY_PERMS).r1, PERM_WAIT, "Restrict narrows perms");

    /* Markers: the owner of any object may stamp one; everyone else's dups inherit. */
    SvcResult mk = SysDuplicateHandle(port, PERM_SEND, 0xBEEF);
    CheckEq(QueryHandle((Handle)mk.r1, QUERY_MARKER).r1, 0xBEEF,
            "the owner stamps a marker on a port dup");
    SvcResult mk_ev = SysDuplicateHandle(ev, PERM_SEND, 0xBEEF);
    CheckEq(QueryHandle((Handle)mk_ev.r1, QUERY_MARKER).r1, 0xBEEF,
            "the owner stamps a marker on an event dup");
    SvcResult mk_mem = SysDuplicateHandle(mem, PERM_MAP, 0xBEEF);
    CheckEq(QueryHandle((Handle)mk_mem.r1, QUERY_MARKER).r1, 0xBEEF,
            "the owner stamps a marker on a memory dup");

    /* A task in a kitten Space is owned by that Space, not by us. */
    Kitten mk_k;
    KittenCreate(&mk_k, kCodeQuit42, sizeof(kCodeQuit42));
    SvcResult mk_t = SysDuplicateHandle(mk_k.task, PERM_WAIT, 0x99);
    CheckEq(QueryHandle((Handle)mk_t.r1, QUERY_MARKER).r1, MARKER_NONE,
            "a non-owner's dup keeps the source's marker");
    SvcResult mk_sp = SysDuplicateHandle(mk_k.space, PERM_WAIT, 0x77);
    CheckEq(QueryHandle((Handle)mk_sp.r1, QUERY_MARKER).r1, 0x77,
            "the parent stamps a marker on its child Space");
    SysCloseHandle((Handle)mk_t.r1);
    SysCloseHandle((Handle)mk_sp.r1);
    SysCloseHandle((Handle)mk_mem.r1);
    KittenFree(&mk_k);

    /* Closing invalidates: a stale value is rejected even after the slot is reused. */
    Handle stale = (Handle)dup.r1;
    CheckEq(SysCloseHandle(stale), ZUZU_OK, "Close OK");
    CheckEq(SysCloseHandle(stale), ERR_BADHANDLE, "double Close -> BADHANDLE");
    Handle reuse = SysCreateEvent();
    CheckEq(QueryHandle(stale, QUERY_TYPE).r0, ERR_BADHANDLE,
            "stale handle stays invalid after slot reuse (generation)");
    Check(reuse >= 0 && reuse != stale, "reused slot gets a new generation");
    SysCloseHandle(reuse);

    CheckEq(DestroyHandle(ev), ZUZU_OK, "Destroy(event) OK");
    CheckEq(QueryHandle(ev, QUERY_TYPE).r0, ERR_BADHANDLE, "destroyed handle is gone");

    SysCloseHandle((Handle)dup2.r1);
    SysCloseHandle((Handle)mk.r1);
    SysCloseHandle((Handle)mk_ev.r1);
    SysCloseHandle(port);
    SysCloseHandle(mem);

    /* Exhaust the table: creation must fail cleanly with NOMEM, and recover. */
    static Handle many[1100];
    int made = 0;
    Handle h;
    while (made < 1100 && (h = SysCreateEvent()) >= 0)
        many[made++] = h;
    Check(made > 100 && made < 1100, "handle table is bounded");
    CheckEq(SysCreateEvent(), ERR_NOMEM, "full handle table -> NOMEM");
    for (int i = 0; i < made; i++)
        SysCloseHandle(many[i]);
    Handle again = SysCreateEvent();
    Check(again >= 0, "table recovers after the handles are closed");
    SysCloseHandle(again);
}

/* ---------------- 3. memory ---------------- */

static void TestMemory(void)
{
    BeginSection("memory");

    uint8_t *a = MapAnonMem(8192, 0, PROT_RW);
    Check(!IsErrPtr(a) && ((VirtAddr)a % 4096) == 0, "MapAnonMem returns a page-aligned address");
    volatile uint32_t *p = (volatile uint32_t *)a;
    CheckEq((int32_t)p[0], 0, "fresh anon memory reads as zero (page 0)");
    CheckEq((int32_t)p[1024], 0, "fresh anon memory reads as zero (page 1)");
    p[0] = 0xA5A5A5A5u;
    p[1024] = 0x5A5A5A5Au;
    CheckEq((int32_t)p[0], (int32_t)0xA5A5A5A5u, "anon memory is writable (page 0)");
    CheckEq((int32_t)p[1024], (int32_t)0x5A5A5A5Au, "anon memory is writable (page 1)");

    CheckEq(PtrErr(MapAnonMem(0, 0, PROT_RW)), ERR_BADARG, "size 0 -> BADARG");
    CheckEq(PtrErr(MapAnonMem(4097, 0, PROT_RW)), ERR_BADARG, "unaligned size -> BADARG");
    CheckEq(PtrErr(MapAnonMem(33u * 1024 * 1024, 0, PROT_RW)), ERR_OVERFLOW,
            "over the 32MB cap -> OVERFLOW");

    uint8_t *fixed = MapAnonMem(4096, 0x30000000u, PROT_RW);
    CheckEq((int32_t)(intptr_t)fixed, 0x30000000, "a free page-aligned hint is honored");
    CheckEq(PtrErr(MapAnonMem(4096, 0x30000000u, PROT_RW)), ERR_NOMEM,
            "mapping over an existing region -> NOMEM");
    CheckEq(PtrErr(MapAnonMem(4096, 0x90000000u, PROT_RW)), ERR_BADARG,
            "hint above the user VA top -> BADARG");

    CheckEq(UnmapMem(fixed), ZUZU_OK, "Unmap(region start) OK");
    CheckEq(UnmapMem(fixed), ERR_NOENT, "Unmap twice -> NOENT");
    CheckEq(UnmapMem(a + 4096), ERR_BADARG, "Unmap(inside a region) -> BADARG");
    CheckEq(UnmapMem((void *)0x7000000u), ERR_NOENT, "Unmap(unmapped address) -> NOENT");

    CheckEq(ProtectMem((VirtAddr)a, 8192, PROT_READ), ZUZU_OK, "Protect(read-only) OK");
    CheckEq(ProtectMem((VirtAddr)a, 8192, PROT_RW), ZUZU_OK, "Protect(read-write) OK");
    CheckEq(ProtectMem((VirtAddr)a, 8192, PROT_READ | PROT_EXEC), ZUZU_OK, "Protect(read+exec) OK");
    CheckEq(ProtectMem((VirtAddr)a, 8192, PROT_WRITE | PROT_EXEC), ERR_BADARG, "W+X is refused");
    CheckEq(ProtectMem((VirtAddr)a, 8192, (MemProt)8), ERR_BADARG, "unknown prot bits are refused");
    CheckEq(ProtectMem((VirtAddr)a, 0, PROT_READ), ERR_BADARG, "Protect(size 0) -> BADARG");
    CheckEq(ProtectMem((VirtAddr)a + 1, 4096, PROT_READ), ERR_BADARG,
            "Protect(unaligned va) -> BADARG");
    CheckEq(ProtectMem((VirtAddr)a, 100, PROT_READ), ERR_BADARG,
            "Protect(unaligned size) -> BADARG");
    CheckEq(ProtectMem(0xC0000000u, 4096, PROT_READ), ERR_BADARG,
            "Protect(kernel range) -> BADARG");
    ProtectMem((VirtAddr)a, 8192, PROT_RW);
    CheckEq(UnmapMem(a), ZUZU_OK, "Unmap(anon) OK");

    /* Protect and unmap across several kernel entries */
    const uint32_t wide_pages = 300;
    const size_t wide_bytes = (size_t)wide_pages * 4096;
    uint8_t *wide = MapAnonMem(wide_bytes, 0, PROT_RW);
    Check(!IsErrPtr(wide), "MapAnonMem(300 pages) OK");
    if (!IsErrPtr(wide)) {
        for (uint32_t i = 0; i < wide_pages; i++)
            wide[i * 4096] = (uint8_t)i;
        CheckEq(ProtectMem((VirtAddr)wide, wide_bytes, PROT_READ), ZUZU_OK,
                "Protect(300 pages, read-only) OK");
        bool intact = true;
        for (uint32_t i = 0; i < wide_pages; i++)
            intact &= wide[i * 4096] == (uint8_t)i;
        Check(intact, "300 read-only pages keep their contents");
        CheckEq(ProtectMem((VirtAddr)wide + 64 * 4096, wide_bytes - 64 * 4096, PROT_READ), ZUZU_OK,
                "Protect(tail, same protection) OK");
        CheckEq(ProtectMem((VirtAddr)wide + 64 * 4096, wide_bytes - 64 * 4096, PROT_RW), ERR_BADARG,
                "Protect(tail, other protection) -> BADARG");
        CheckEq(ProtectMem((VirtAddr)wide, wide_bytes, PROT_RW), ZUZU_OK,
                "Protect(300 pages, read-write) OK");
        for (uint32_t i = 0; i < wide_pages; i++)
            wide[i * 4096] = (uint8_t)(i + 1);
        intact = true;
        for (uint32_t i = 0; i < wide_pages; i++)
            intact &= wide[i * 4096] == (uint8_t)(i + 1);
        Check(intact, "all 300 pages are writable again");
        CheckEq(UnmapMem(wide), ZUZU_OK, "Unmap(300 pages) OK");
        CheckEq(UnmapMem(wide), ERR_NOENT, "the whole 300-page region is gone");
    }

    uint32_t *code = MapAnonMem(4096, 0, PROT_RW);
    Check(!IsErrPtr(code), "MapAnonMem(code page) OK");
    if (!IsErrPtr(code)) {
        int (*fn)(void) = (int (*)(void))(VirtAddr)code;
        memcpy(code, kFnRet42, sizeof(kFnRet42));
        CheckEq(ProtectMem((VirtAddr)code, 4096, PROT_READ | PROT_EXEC), ZUZU_OK,
                "Protect(written page, read-exec) OK");
        CheckEq(fn(), 42, "code written then made executable runs");
        CheckEq(ProtectMem((VirtAddr)code, 4096, PROT_RW), ZUZU_OK,
                "Protect(code page, read-write) OK");
        memcpy(code, kFnRet7, sizeof(kFnRet7));
        CheckEq(ProtectMem((VirtAddr)code, 4096, PROT_READ | PROT_EXEC), ZUZU_OK,
                "Protect(rewritten page, read-exec) OK");
        CheckEq(fn(), 7, "rewritten code runs, not the stale instructions");
        CheckEq(UnmapMem(code), ZUZU_OK, "Unmap(code page) OK");
    }

    CheckEq(CreateMem(MEM_MAX_PAGES + 1, 0), ERR_OVERFLOW,
            "CreateMem above MEM_MAX_PAGES -> OVERFLOW");

    /* Shared memory objects */
    Handle mem = CreateMem(2, 0);
    Check(mem >= 0, "CreateMem(2) OK");
    uint8_t *m = MapMem(mem, 0, PROT_RW);
    Check(!IsErrPtr(m) && ((VirtAddr)m % 4096) == 0, "MapMem(mem) OK");
    memset((void *)m, 0x77, 8192);
    CheckEq(((volatile uint8_t *)m)[8191], 0x77, "shared memory spans both pages");
    CheckEq(PtrErr(MapMem(mem, 0, PROT_RW)), ERR_BUSY, "mapping a handle twice -> BUSY");

    SvcResult nomap = SysDuplicateHandle(mem, PERM_WAIT, MARKER_NONE);
    CheckEq(PtrErr(MapMem((Handle)nomap.r1, 0, PROT_RW)), ERR_NOPERM,
            "MapMem without PERM_MAP -> NOPERM");
    SysCloseHandle((Handle)nomap.r1);

    CheckEq(PtrErr(MapMem(5000, 0, PROT_RW)), ERR_BADHANDLE, "MapMem(invalid handle) -> BADHANDLE");
    Handle ev = SysCreateEvent();
    CheckEq(PtrErr(MapMem(ev, 0, PROT_RW)), ERR_BADTYPE, "MapMem(event) -> BADTYPE");
    SysCloseHandle(ev);

    CheckEq(SysCloseHandle(mem), ZUZU_OK, "Close(mapped mem handle) OK");
    CheckEq(UnmapMem(m), ERR_NOENT, "closing the handle unmapped the region");

    CheckEq(CreateMem(0, 0), ERR_BADARG, "CreateMem(0) -> BADARG");
    CheckEq(CreateMem(PagesMoreThanRam(), 0), ERR_OVERFLOW, "CreateMem(more than RAM) -> OVERFLOW");

    /* Contiguous and uncached memory */
    CheckEq(CreateMem(1, (CreateMemoryFlags)0x80), ERR_BADARG, "CreateMem(unknown flag) -> BADARG");
    CheckEq(CreateMem(1, MEM_UNCACHED), ERR_BADARG, "MEM_UNCACHED without MEM_CONTIG -> BADARG");
    CheckEq(CreateMem(0, MEM_CONTIG), ERR_BADARG, "CreateMem(0, MEM_CONTIG) -> BADARG");
    CheckEq(CreateMem(PagesMoreThanRam(), MEM_CONTIG), ERR_NOMEM, "MEM_CONTIG larger than RAM -> NOMEM");

    for (int round = 0; round < 2; round++) {
        Handle warm = CreateMem(4, MEM_CONTIG);
        uint8_t *wp = MapMem(warm, 0, PROT_RW);
        memset((void *)wp, 1, 16384);
        SysCloseHandle(warm);
    }
    SleepAndSettle();
    uint32_t contig_before = PagesFree();
    Handle cm = CreateMem(4, MEM_CONTIG);
    Check(cm >= 0, "CreateMem(4, MEM_CONTIG) OK");
    SleepAndSettle();
    CheckEq((int32_t)PagesFree(), (int32_t)contig_before - 4,
            "MEM_CONTIG allocates every page up front");
    volatile uint8_t *cp = MapMem(cm, 0, PROT_RW);
    Check(!IsErrPtr((void *)cp), "MapMem(MEM_CONTIG) OK");
    bool contig_zero = true;
    for (size_t i = 0; i < 4 * 4096; i++)
        contig_zero = contig_zero && (cp[i] == 0);
    Check(contig_zero, "MEM_CONTIG memory is zeroed");
    SysCloseHandle(cm);
    SleepAndSettle();
    CheckEq((int32_t)PagesFree(), (int32_t)contig_before, "closing MEM_CONTIG memory frees every page");

    Handle um = CreateMem(2, MEM_CONTIG | MEM_UNCACHED);
    Check(um >= 0, "CreateMem(2, CONTIG|UNCACHED) OK");
    CheckEq(PtrErr(MapMem(um, 0, PROT_READ | PROT_EXEC)), ERR_NOPERM,
            "mapping uncached memory executable -> NOPERM");
    volatile uint8_t *up = MapMem(um, 0, PROT_RW);
    Check(!IsErrPtr((void *)up), "MapMem(uncached) OK");
    bool uncached_zero = true;
    for (size_t i = 0; i < 2 * 4096; i++)
        uncached_zero = uncached_zero && (up[i] == 0);
    Check(uncached_zero, "uncached memory is zeroed");
    up[0] = 0xA5;
    up[8191] = 0x5A;
    Check(up[0] == 0xA5 && up[8191] == 0x5A, "uncached memory reads back what was written");
    Check(ProtectMem((VirtAddr)up, 8192, PROT_READ | PROT_EXEC) != ZUZU_OK,
          "ProtectMem(uncached, +X) refused");
    SysCloseHandle(um);

    /* No page leaks across map/touch/unmap. A warm-up as long as the measured
     * loop absorbs lazy one-time kernel allocations before the baseline is taken. */
    for (int round = 0; round < 40; round++) {
        uint8_t *w = MapAnonMem(16384, 0, PROT_RW);
        memset((void *)w, 1, 16384);
        UnmapMem(w);
        Handle sm = CreateMem(4, 0);
        uint8_t *sv = MapMem(sm, 0, PROT_RW);
        memset((void *)sv, 2, 16384);
        SysCloseHandle(sm);
    }
    SleepAndSettle();
    uint32_t before = PagesFree();
    for (int i = 0; i < 40; i++) {
        uint8_t *w = MapAnonMem(16384, 0, PROT_RW);
        memset((void *)w, 1, 16384);
        UnmapMem(w);
        Handle sm = CreateMem(4, 0);
        uint8_t *sv = MapMem(sm, 0, PROT_RW);
        memset((void *)sv, 2, 16384);
        SysCloseHandle(sm);
    }
    SleepAndSettle();
    CheckEq((int32_t)PagesFree(), (int32_t)before,
            "no free-page change after 40 map/touch/unmap rounds");
}

/* ---------------- 3b. litterbox ---------------- */

/* Several lbx budgets' worth, so reclaiming one object takes more than one step. */
#define LBX_TEST_PAGES 300

static void LbxRoundTrip(size_t stride)
{
    Handle h = CreateMem(LBX_TEST_PAGES, 0);
    volatile uint8_t *p = MapMem(h, 0, PROT_RW);
    if (!IsErrPtr((void *)p)) {
        for (size_t i = 0; i < LBX_TEST_PAGES; i += stride)
            p[i * 4096] = (uint8_t)i;
        UnmapMem((void *)p);
    }
    SysCloseHandle(h);
}

/* Eight objects alive at once, closed together. */
static void LbxBatch(void)
{
    Handle hs[8];
    for (int i = 0; i < 8; i++) {
        hs[i] = CreateMem(LBX_TEST_PAGES / 4, 0);
        volatile uint8_t *p = MapMem(hs[i], 0, PROT_RW);
        if (!IsErrPtr((void *)p)) {
            for (size_t j = 0; j < LBX_TEST_PAGES / 4; j++)
                p[j * 4096] = 1;
            UnmapMem((void *)p);
        }
    }
    for (int i = 0; i < 8; i++)
        SysCloseHandle(hs[i]);
}

static void TestLbx(void)
{
    BeginSection("litterbox");

    LbxRoundTrip(1);
    LbxBatch();
    SleepAndSettle();
    CheckEq((int32_t)LbxPending(), 0, "lbx drains its queue after a big close");

    uint32_t before = PagesFree();
    LbxRoundTrip(1);
    SleepAndSettle();
    CheckEq((int32_t)PagesFree(), (int32_t)before,
            "closing a multi-step memory object frees every page");

    for (int round = 0; round < 4; round++)
        LbxRoundTrip(1);
    SleepAndSettle();
    CheckEq((int32_t)PagesFree(), (int32_t)before,
            "reusing reclaimed memory objects frees every page");

    LbxRoundTrip(3);
    SleepAndSettle();
    CheckEq((int32_t)PagesFree(), (int32_t)before,
            "a partly touched memory object frees every page");

    LbxBatch();
    SleepAndSettle();
    CheckEq((int32_t)LbxPending(), 0, "lbx drains several queued objects");
    CheckEq((int32_t)PagesFree(), (int32_t)before,
            "several queued memory objects free every page");
}

/* ---------------- 4. events ---------------- */

typedef struct {
    Handle ev;
    uint32_t bits;
    Duration delay;
    bool broadcast;
} SignalJob;

static int32_t SignalLater(void *p)
{
    SignalJob *j = p;
    Sleep(j->delay);
    return Signal(j->ev, j->bits, j->broadcast);
}

typedef struct {
    Handle ev;
    EventWord got;
    Err status;
    volatile int done;
} WaitJob;

static int32_t WaitForEvent(void *p)
{
    WaitJob *j = p;
    EventWaitResult r = FormatToEventWait(WaitOn(j->ev, 2000));
    j->status = r.status;
    j->got = r.bits;
    j->done = 1;
    return 0;
}

static void TestEvents(void)
{
    BeginSection("events");

    Handle ev = SysCreateEvent();
    EventWaitResult r = FormatToEventWait(WaitOn(ev, TIMEOUT_POLL));
    CheckEq(r.status, ERR_TIMEOUT, "poll on an empty event -> TIMEOUT");

    CheckEq(Signal(ev, 0x5, false), ZUZU_OK, "Signal(0x5) OK");
    CheckEq(Signal(ev, 0x2, false), ZUZU_OK, "Signal(0x2) OK (accumulates)");
    r = FormatToEventWait(WaitOn(ev, TIMEOUT_POLL));
    CheckEq(r.status, ZUZU_OK, "poll after Signal succeeds");
    CheckEq((int32_t)r.bits, 0x7, "Wait returns the OR of the signalled bits");
    r = FormatToEventWait(WaitOn(ev, TIMEOUT_POLL));
    CheckEq(r.status, ERR_TIMEOUT, "bits are cleared on delivery");

    CheckEq(Signal(ev, 0, false), ZUZU_OK, "Signal(0) is accepted");
    CheckEq(Signal(ev, 1u << 31, false), ERR_BADARG, "Signal(bit 31) -> BADARG");
    CheckEq(ArchInvokeSvc(SVC_SIGNAL, ev, 1, 2, 0), ERR_BADARG, "unknown Signal flags -> BADARG");
    CheckEq(Signal(-1, 1, false), ERR_BADHANDLE, "Signal(invalid) -> BADHANDLE");

    Handle port = SysCreatePort();
    CheckEq(Signal(port, 1, false), ERR_BADTYPE, "Signal(port) -> BADTYPE");
    SysCloseHandle(port);

    SvcResult wait_only = SysDuplicateHandle(ev, PERM_WAIT, MARKER_NONE);
    SvcResult send_only = SysDuplicateHandle(ev, PERM_SEND, MARKER_NONE);
    CheckEq(Signal((Handle)wait_only.r1, 1, false), ERR_NOPERM,
            "Signal without PERM_SEND -> NOPERM");
    CheckEq(WaitOn((Handle)send_only.r1, TIMEOUT_POLL).r0, ERR_NOPERM,
            "Wait without PERM_WAIT -> NOPERM");

    uint64_t t0 = NowMs();
    r = FormatToEventWait(WaitOn(ev, 60));
    uint64_t dt = NowMs() - t0;
    CheckEq(r.status, ERR_TIMEOUT, "timed wait on an empty event -> TIMEOUT");
    Check(dt + TickMs() >= 60 && dt <= 60 + 200,
          "timed event wait lasts the timeout (within a tick below, bounded above)");

    /* A waiter in another thread is woken by Signal. */
    SignalJob job = {.ev = ev, .bits = 0x20, .delay = 30, .broadcast = false};
    Worker *sig = WorkerStart(SignalLater, &job);
    Check(sig != NULL, "signaller thread starts");
    r = FormatToEventWait(WaitOn(ev, 2000));
    CheckEq(r.status, ZUZU_OK, "blocked Wait is woken by another thread's Signal");
    CheckEq((int32_t)r.bits, 0x20, "woken with the signalled bit");
    CheckEq(WorkerJoin(sig), ZUZU_OK, "signaller exited cleanly");

    /* Signal wakes one waiter; broadcast wakes all. */
    WaitJob w1 = {.ev = ev}, w2 = {.ev = ev};
    Worker *a = WorkerStart(WaitForEvent, &w1);
    Worker *b = WorkerStart(WaitForEvent, &w2);
    Sleep(40);
    Signal(ev, 0x1, false);
    Sleep(40);
    CheckEq(w1.done + w2.done, 1, "plain Signal wakes exactly one of two waiters");
    Signal(ev, 0x2, false);
    WorkerJoin(a);
    WorkerJoin(b);

    WaitJob w3 = {.ev = ev}, w4 = {.ev = ev};
    a = WorkerStart(WaitForEvent, &w3);
    b = WorkerStart(WaitForEvent, &w4);
    Sleep(40);
    Signal(ev, 0x4, true);
    WorkerJoin(a);
    WorkerJoin(b);
    CheckEq(w3.done + w4.done, 2, "broadcast Signal wakes both waiters");
    CheckEq((int32_t)(w3.got & 0x4), 0x4, "broadcast delivers the bits to the first waiter");

    /* Destroying the last handle wakes waiters with DEAD. */
    Handle doomed = SysCreateEvent();
    WaitJob wd = {.ev = doomed};
    a = WorkerStart(WaitForEvent, &wd);
    Sleep(40);
    SysCloseHandle(doomed);
    WorkerJoin(a);
    CheckEq(wd.status, ERR_DEAD, "closing the event wakes a blocked waiter with DEAD");

    /* Kernel-owned bits cannot be forged from user space. */
    Handle bp = SysCreatePort();
    CheckEq(Bind(EVENT_PORT, ev, bp, 3), ZUZU_OK, "Bind(port) OK");
    CheckEq(Signal(ev, 1u << 3, false), ERR_NOPERM, "Signal on a bound bit -> NOPERM");
    CheckEq(Signal(ev, 1u << 4, false), ZUZU_OK, "other bits on the same event are fine");
    r = FormatToEventWait(WaitOn(ev, TIMEOUT_POLL));
    CheckEq((int32_t)r.bits, 1 << 4, "only the unbound bit was delivered");

    CheckEq(Bind(EVENT_PORT, ev, bp, 31), ERR_BADARG, "Bind(bit 31) -> BADARG");
    CheckEq(Bind(EVENT_PORT, ev, ev, 5), ERR_BADTYPE, "Bind(port, <event handle>) -> BADTYPE");
    CheckEq(Bind(EVENT_PORT, ev, -1, 5), ERR_BADHANDLE, "Bind(invalid target) -> BADHANDLE");
    CheckEq(Bind((EventType)99, ev, bp, 5), ERR_BADARG, "Bind(unknown type) -> BADARG");
    CheckEq(Bind(EVENT_PORT, bp, bp, 5), ERR_BADTYPE, "Bind(<non-event>, ...) -> BADTYPE");
    CheckEq(Bind(EVENT_PORT, (Handle)send_only.r1, bp, 5), ERR_NOPERM,
            "Bind without PERM_CNTL on the event -> NOPERM");
    SvcResult no_wait_port = SysDuplicateHandle(bp, PERM_SEND, MARKER_NONE);
    CheckEq(Bind(EVENT_PORT, ev, (Handle)no_wait_port.r1, 5), ERR_NOPERM,
            "Bind without PERM_WAIT on the target -> NOPERM");
    SysCloseHandle((Handle)no_wait_port.r1);
    CheckEq(BindIrq(ev, 5000, 0), ERR_BADHANDLE, "BindIrq(invalid device) -> BADHANDLE");
    Handle shm = CreateMem(1, 0);
    CheckEq(BindIrq(ev, shm, 0), ERR_BADTYPE, "BindIrq(non-device memory) -> BADTYPE");
    SysCloseHandle(shm);

    SysCloseHandle((Handle)wait_only.r1);
    SysCloseHandle((Handle)send_only.r1);
    SysCloseHandle(bp);
    SysCloseHandle(ev);
}

/* ---------------- 4a. event masks (#44) ---------------- */

typedef struct {
    Handle ev;
    EventWord mask;
    bool all;
    EventWord got;
    Err status;
    volatile int done;
} MaskJob;

static int32_t WaitMasked(void *p)
{
    MaskJob *j = p;
    EventWaitResult r = WaitOnEvent(j->ev, 2000, j->mask, j->all);
    j->status = r.status;
    j->got = r.bits;
    j->done = 1;
    return 0;
}

static void TestEventMasks(void)
{
    BeginSection("event masks");

    Handle ev = SysCreateEvent();
    EventWaitResult r;

    /* Mask 0 keeps the old behaviour: every pending bit, all cleared. */
    Signal(ev, 0x5, false);
    r = WaitOnEvent(ev, TIMEOUT_POLL, 0, false);
    CheckEq(r.status, ZUZU_OK, "mask 0 takes any pending bit");
    CheckEq((int32_t)r.bits, 0x5, "mask 0 returns every pending bit");
    CheckEq(WaitOnEvent(ev, TIMEOUT_POLL, 0, false).status, ERR_TIMEOUT, "and clears them all");

    /* A mask takes only its own bits and leaves the rest pending. */
    Signal(ev, 0x2, false);
    CheckEq(WaitOnEvent(ev, TIMEOUT_POLL, 0x1, false).status, ERR_TIMEOUT,
            "a pending bit outside the mask does not satisfy the wait");
    r = WaitOnEvent(ev, TIMEOUT_POLL, 0x2, false);
    CheckEq(r.status, ZUZU_OK, "the bit is still pending for a waiter that wants it");
    CheckEq((int32_t)r.bits, 0x2, "and is delivered to it");

    Signal(ev, 0x3, false);
    r = WaitOnEvent(ev, TIMEOUT_POLL, 0x1, false);
    CheckEq((int32_t)r.bits, 0x1, "a masked wait returns only the bits in its mask");
    r = WaitOnEvent(ev, TIMEOUT_POLL, 0, false);
    CheckEq((int32_t)r.bits, 0x2, "and clears only those");

    /* A Signal wakes only a waiter whose mask matches. */
    MaskJob want0 = {.ev = ev, .mask = 0x1};
    MaskJob want1 = {.ev = ev, .mask = 0x2};
    Worker *a = WorkerStart(WaitMasked, &want0);
    Worker *b = WorkerStart(WaitMasked, &want1);
    Sleep(40);
    Signal(ev, 0x2, false);
    Sleep(40);
    CheckEq(want1.done, 1, "Signal wakes the waiter whose mask matches");
    CheckEq((int32_t)want1.got, 0x2, "with its bit");
    CheckEq(want0.done, 0, "a waiter whose mask does not match stays blocked");
    Signal(ev, 0x1, false);
    WorkerJoin(a);
    WorkerJoin(b);
    CheckEq(want0.status, ZUZU_OK, "the other waiter wakes on its own bit");
    CheckEq((int32_t)want0.got, 0x1, "with only that bit");

    /* Broadcast wakes every matching waiter, and only those. */
    MaskJob bc1 = {.ev = ev, .mask = 0x4};
    MaskJob bc2 = {.ev = ev, .mask = 0x4 | 0x8};
    MaskJob bc3 = {.ev = ev, .mask = 0x10};
    a = WorkerStart(WaitMasked, &bc1);
    b = WorkerStart(WaitMasked, &bc2);
    Worker *c = WorkerStart(WaitMasked, &bc3);
    Sleep(40);
    Signal(ev, 0x4, true);
    Sleep(40);
    CheckEq(bc1.done + bc2.done, 2, "broadcast wakes every waiter whose mask matches");
    Check(bc1.got == 0x4 && bc2.got == 0x4, "each gets the shared bit");
    CheckEq(bc3.done, 0, "a waiter with a different mask stays blocked");
    Signal(ev, 0x10, false);
    WorkerJoin(a);
    WorkerJoin(b);
    WorkerJoin(c);
    CheckEq(WaitOnEvent(ev, TIMEOUT_POLL, 0, false).status, ERR_TIMEOUT,
            "the broadcast bit was cleared once delivered");

    /* WAIT_ALL */
    CheckEq(WaitOnEvent(ev, TIMEOUT_POLL, 0, true).status, ERR_BADARG, "WAIT_ALL with mask 0 -> BADARG");

    Signal(ev, 0x1, false);
    CheckEq(WaitOnEvent(ev, TIMEOUT_POLL, 0x3, true).status, ERR_TIMEOUT,
            "WAIT_ALL is not satisfied by part of its mask");
    Signal(ev, 0x2, false);
    r = WaitOnEvent(ev, TIMEOUT_POLL, 0x3, true);
    CheckEq(r.status, ZUZU_OK, "WAIT_ALL returns once every bit is pending");
    CheckEq((int32_t)r.bits, 0x3, "with the whole mask");

    Signal(ev, 0x1 | 0x4, false);
    r = WaitOnEvent(ev, TIMEOUT_POLL, 0x5, true);
    CheckEq((int32_t)r.bits, 0x5, "WAIT_ALL returns exactly its mask");
    CheckEq(WaitOnEvent(ev, TIMEOUT_POLL, 0, false).status, ERR_TIMEOUT, "and clears it");

    MaskJob all = {.ev = ev, .mask = 0x3, .all = true};
    a = WorkerStart(WaitMasked, &all);
    Sleep(40);
    Signal(ev, 0x1, false);
    Sleep(40);
    CheckEq(all.done, 0, "a blocked WAIT_ALL waiter ignores a partial signal");
    Signal(ev, 0x2, false);
    WorkerJoin(a);
    CheckEq(all.status, ZUZU_OK, "it wakes when the last bit arrives");
    CheckEq((int32_t)all.got, 0x3, "with every bit of its mask");

    SysCloseHandle(ev);
}

/* ---------------- 5. ipc ---------------- */

enum {
    OP_ECHO = 1,   /* reply the request bytes, each XOR 0xFF */
    OP_MARKER,     /* reply the sender's marker */
    OP_GRANT_INFO, /* reply {granted handle, its type, its perms}; close it */
    OP_GRANT_BACK, /* reply 4 bytes and grant the caller a send-only event dup */
    OP_DIE,        /* exit without replying */
    OP_BIG_REPLY   /* try an oversized Reply, record the rc, then reply properly */
};

typedef struct {
    Handle port;
    Handle ev; /* an event the server can grant back */
    volatile int32_t big_reply_rc;
    volatile uint32_t served;
} Server;

static int32_t RunServer(void *p)
{
    Server *s = p;
    for (;;) {
        PortWaitResult r = FormatToPortWait(WaitOn(s->port, 5000));
        if (r.status == ERR_TIMEOUT)
            continue;
        if (r.status != ZUZU_OK)
            return r.status; /* DEAD once the test closes the port */
        s->served++;

        uint8_t req[MSG_BUF_SIZE];
        uint32_t len = r.xlen > MSG_BUF_SIZE ? MSG_BUF_SIZE : r.xlen;
        memcpy(req, GetMessageBox(), len);
        uint32_t op = 0;
        if (len >= 4)
            memcpy(&op, req, 4);

        switch (op) {
        case OP_ECHO: {
            uint8_t *out = GetMessageBox();
            for (uint32_t i = 4; i < len; i++)
                out[i - 4] = (uint8_t)(req[i] ^ 0xFF);
            Reply(len > 4 ? len - 4 : 0, -1);
        } break;
        case OP_MARKER: {
            uint32_t m = (uint32_t)r.sender;
            memcpy(GetMessageBox(), &m, 4);
            Reply(4, -1);
        } break;
        case OP_GRANT_INFO: {
            uint32_t info[3] = {(uint32_t)r.granted, 0, 0};
            if (r.granted >= 0) {
                info[1] = (uint32_t)QueryHandle(r.granted, QUERY_TYPE).r1;
                info[2] = (uint32_t)QueryHandle(r.granted, QUERY_PERMS).r1;
                SysCloseHandle(r.granted);
            }
            memcpy(GetMessageBox(), info, sizeof(info));
            Reply(sizeof(info), -1);
        } break;
        case OP_GRANT_BACK: {
            SvcResult d = SysDuplicateHandle(s->ev, PERM_SEND | PERM_TXFR, MARKER_NONE);
            memcpy(GetMessageBox(), "ok!!", 4);
            Reply(4, (Handle)d.r1);
            SysCloseHandle((Handle)d.r1);
        } break;
        case OP_DIE:
            return 99;
        case OP_BIG_REPLY:
            s->big_reply_rc = Reply(MSG_BUF_SIZE + 1, -1);
            Reply(0, -1);
            break;
        default:
            if (r.granted >= 0)
                SysCloseHandle(r.granted);
            memcpy(GetMessageBox(), "????", 4);
            Reply(4, -1);
            break;
        }
    }
}

static SvcResult Rpc(Handle port, uint32_t op, const void *body, uint32_t blen, Handle grant)
{
    uint8_t *buf = GetMessageBox();
    memcpy(buf, &op, 4);
    if (blen)
        memcpy(buf + 4, body, blen);
    return Call(port, 4 + blen, grant);
}

typedef struct {
    Handle port;
    uint32_t op;
} CallerJob;

static int32_t CallOnce(void *p)
{
    CallerJob *j = p;
    SvcResult r = Rpc(j->port, j->op, NULL, 0, -1);
    return (Err)r.r0;
}

static void TestIpc(void)
{
    BeginSection("ipc");

    Server srv = {.port = SysCreatePort(), .ev = SysCreateEvent()};
    Worker *sw = WorkerStart(RunServer, &srv);
    Check(srv.port >= 0 && sw != NULL, "server thread starts");

    uint8_t body[16];
    for (int i = 0; i < 16; i++)
        body[i] = (uint8_t)(i * 3 + 1);

    SvcResult r = Rpc(srv.port, OP_ECHO, body, sizeof(body), -1);
    CheckEq(r.r0, ZUZU_OK, "Call OK");
    CheckEq(r.r1, 16, "reply length is reported in r1");
    CheckEq(r.r3, -1, "no grant -> granted == -1");
    bool match = true;
    for (int i = 0; i < 16; i++)
        match &= ((uint8_t *)GetMessageBox())[i] == (uint8_t)(body[i] ^ 0xFF);
    Check(match, "reply payload round-trips through the message box");

    r = Rpc(srv.port, OP_ECHO, NULL, 0, -1);
    CheckEq(r.r0, ZUZU_OK, "zero-length request OK");
    CheckEq(r.r1, 0, "zero-length reply");

    uint8_t big[MSG_BUF_SIZE];
    memset(big, 0x11, sizeof(big));
    memcpy(GetMessageBox(), big, sizeof(big));
    uint32_t op = OP_ECHO;
    memcpy(GetMessageBox(), &op, 4);
    r = Call(srv.port, MSG_BUF_SIZE, -1);
    CheckEq(r.r0, ZUZU_OK, "maximum-size request OK");
    CheckEq(r.r1, MSG_BUF_SIZE - 4, "maximum-size reply length");
    CheckEq(Call(srv.port, MSG_BUF_SIZE + 1, -1).r0, ERR_OVERFLOW,
            "request over MSG_BUF_SIZE -> OVERFLOW");

    CheckEq(Call(-1, 4, -1).r0, ERR_BADHANDLE, "Call(invalid) -> BADHANDLE");
    Handle ev = SysCreateEvent();
    CheckEq(Call(ev, 4, -1).r0, ERR_BADTYPE, "Call(event) -> BADTYPE");
    SysCloseHandle(ev);
    SvcResult no_send = SysDuplicateHandle(srv.port, PERM_WAIT, MARKER_NONE);
    CheckEq(Call((Handle)no_send.r1, 4, -1).r0, ERR_NOPERM, "Call without PERM_SEND -> NOPERM");

    /* Markers */
    SvcResult marked = SysDuplicateHandle(srv.port, PERM_SEND, 0xBEEF);
    r = Rpc((Handle)marked.r1, OP_MARKER, NULL, 0, -1);
    uint32_t seen = 0;
    memcpy(&seen, GetMessageBox(), 4);
    CheckEq((int32_t)seen, 0xBEEF, "receiver sees the sender's marker");
    r = Rpc(srv.port, OP_MARKER, NULL, 0, -1);
    memcpy(&seen, GetMessageBox(), 4);
    CheckEq((int32_t)seen, MARKER_NONE, "unmarked caller has marker 0");
    SysCloseHandle((Handle)marked.r1);
    SysCloseHandle((Handle)no_send.r1);

    /* Grants: perms copy verbatim and PERM_TXFR is required. */
    Handle gev = SysCreateEvent();
    SvcResult no_txfr = SysDuplicateHandle(gev, PERM_SEND, MARKER_NONE);
    CheckEq(Rpc(srv.port, OP_GRANT_INFO, NULL, 0, (Handle)no_txfr.r1).r0, ERR_NOPERM,
            "granting a handle without TXFR -> NOPERM");
    SysCloseHandle((Handle)no_txfr.r1);
    SvcResult gd = SysDuplicateHandle(gev, PERM_SEND | PERM_TXFR, MARKER_NONE);
    r = Rpc(srv.port, OP_GRANT_INFO, NULL, 0, (Handle)gd.r1);
    CheckEq(r.r0, ZUZU_OK, "Call with a grant OK");
    uint32_t info[3];
    memcpy(info, GetMessageBox(), sizeof(info));
    Check((int32_t)info[0] >= 0, "receiver got a handle");
    CheckEq((int32_t)info[1], ZH_EVENT, "granted handle keeps its type");
    CheckEq((int32_t)info[2], PERM_SEND | PERM_TXFR, "granted handle keeps its perms verbatim");
    CheckEq(QueryHandle((Handle)gd.r1, QUERY_TYPE).r0, ZUZU_OK, "the sender still owns its handle");
    CheckEq(Call(srv.port, 4, 5000).r0, ERR_BADHANDLE, "granting an invalid handle -> BADHANDLE");
    SysCloseHandle((Handle)gd.r1);
    SysCloseHandle(gev);

    r = Rpc(srv.port, OP_GRANT_BACK, NULL, 0, -1);
    CheckEq(r.r0, ZUZU_OK, "Reply with a grant OK");
    Check(r.r3 >= 0, "caller receives the granted handle in r3");
    CheckEq(QueryHandle((Handle)r.r3, QUERY_PERMS).r1, PERM_SEND | PERM_TXFR,
            "reply-granted perms are verbatim");
    CheckEq(Signal((Handle)r.r3, 1, false), ZUZU_OK, "the granted handle works");
    WaitOn(srv.ev, TIMEOUT_POLL);
    SysCloseHandle((Handle)r.r3);

    srv.big_reply_rc = 0;
    r = Rpc(srv.port, OP_BIG_REPLY, NULL, 0, -1);
    CheckEq(r.r0, ZUZU_OK, "caller still gets its reply after a refused oversized Reply");
    CheckEq(srv.big_reply_rc, ERR_OVERFLOW, "Reply over MSG_BUF_SIZE -> OVERFLOW");

    CheckEq(Reply(0, -1), ERR_BADHANDLE, "Reply with no call outstanding -> BADHANDLE");
    uint32_t served = srv.served;
    Check(served >= 8, "server counted the calls");

    /* A server that dies mid-call fails its caller with DEAD. */
    Server doomed = {.port = SysCreatePort(), .ev = -1};
    Worker *dw = WorkerStart(RunServer, &doomed);
    CheckEq(Rpc(doomed.port, OP_DIE, NULL, 0, -1).r0, ERR_DEAD,
            "server exiting mid-call -> caller gets DEAD");
    CheckEq(WorkerJoin(dw), 99, "dying server exit status");
    SysCloseHandle(doomed.port);

    /* Closing the port fails queued callers and blocked receivers. */
    Handle lone = SysCreatePort();
    CallerJob cj = {.port = lone, .op = OP_ECHO};
    Worker *cw = WorkerStart(CallOnce, &cj);
    Sleep(40);
    SysCloseHandle(lone);
    CheckEq(WorkerJoin(cw), ERR_DEAD, "closing a port fails a queued caller with DEAD");

    Server idle = {.port = SysCreatePort(), .ev = -1};
    Worker *iw = WorkerStart(RunServer, &idle);
    Sleep(40);
    SysCloseHandle(idle.port);
    CheckEq(WorkerJoin(iw), ERR_DEAD, "closing a port fails a blocked receiver with DEAD");

    /* ReplyRecv chains. */
    Handle p2 = SysCreatePort();
    CallerJob c1 = {.port = p2, .op = OP_ECHO};
    Worker *c1w = WorkerStart(CallOnce, &c1);
    PortWaitResult got = FormatToPortWait(WaitOn(p2, 2000));
    CheckEq(got.status, ZUZU_OK, "WaitOn(port) receives the call");
    CallerJob c2 = {.port = p2, .op = OP_ECHO};
    Worker *c2w = WorkerStart(CallOnce, &c2);
    Sleep(40);
    SvcResult rr = ReplyRecv(0, -1, p2, 2000);
    CheckEq(rr.r0, ZUZU_OK, "ReplyRecv replies and receives the next call");
    CheckEq(WorkerJoin(c1w), ZUZU_OK, "first caller completed");
    Reply(0, -1);
    CheckEq(WorkerJoin(c2w), ZUZU_OK, "second caller completed");
    CheckEq(WaitOn(p2, TIMEOUT_POLL).r0, ERR_TIMEOUT, "poll on an idle port -> TIMEOUT");
    uint64_t t0 = NowMs();
    CheckEq(WaitOn(p2, 50).r0, ERR_TIMEOUT, "timed wait on an idle port -> TIMEOUT");
    Check(NowMs() - t0 + TickMs() >= 50,
          "port timed wait lasts at least the timeout (minus a tick)");

    /* A bound port raises its event bit when a caller is queued. */
    Handle pev = SysCreateEvent();
    CheckEq(Bind(EVENT_PORT, pev, p2, 2), ZUZU_OK, "Bind(port, bit 2) OK");
    CallerJob c3 = {.port = p2, .op = OP_ECHO};
    Worker *c3w = WorkerStart(CallOnce, &c3);
    EventWaitResult er = FormatToEventWait(WaitOn(pev, 2000));
    CheckEq(er.status, ZUZU_OK, "queued caller wakes the bound event");
    CheckEq((int32_t)(er.bits & (1u << 2)), 1 << 2, "the bound bit is the one raised");
    got = FormatToPortWait(WaitOn(p2, TIMEOUT_POLL));
    CheckEq(got.status, ZUZU_OK, "the queued call is there to receive");
    Reply(0, -1);
    CheckEq(WorkerJoin(c3w), ZUZU_OK, "bound-port caller completed");
    SysCloseHandle(pev);
    SysCloseHandle(p2);

    CheckEq(WaitOn(-1, 0).r0, ERR_BADHANDLE, "WaitOn(invalid) -> BADHANDLE");
    Handle mem = CreateMem(1, 0);
    CheckEq(WaitOn(mem, 0).r0, ERR_BADTYPE, "WaitOn(mem) -> BADTYPE");
    SysCloseHandle(mem);

    SysCloseHandle(srv.port);
    WorkerJoin(sw);
    SysCloseHandle(srv.ev);
}

/* ---------------- 4b. multi-observer bindings ---------------- */

static int32_t SleepThenExit3(void *p)
{
    Sleep((Duration)(uintptr_t)p);
    return 3;
}

static EventWord PollBits(Handle ev)
{
    EventWaitResult r = FormatToEventWait(WaitOn(ev, 1000));
    return r.status == ZUZU_OK ? r.bits : 0;
}

static void TestObservers(void)
{
    BeginSection("multi-observer binds");

    Handle e[6];
    for (int i = 0; i < 6; i++)
        e[i] = SysCreateEvent();

    /* Several events on one task; a retarget; a full table. */
    Worker *w = WorkerStart(SleepThenExit3, (void *)(uintptr_t)120);
    CheckEq(Bind(EVENT_TASK, e[0], w->task, 2), ZUZU_OK, "first observer on a task");
    CheckEq(Bind(EVENT_TASK, e[1], w->task, 5), ZUZU_OK, "second observer on the same task");
    CheckEq(Bind(EVENT_TASK, e[0], w->task, 3), ZUZU_OK,
            "re-binding the same event just moves its bit");
    CheckEq(Bind(EVENT_TASK, e[2], w->task, 1), ZUZU_OK, "third observer");
    CheckEq(Bind(EVENT_TASK, e[3], w->task, 4), ZUZU_OK, "fourth observer");
    Handle fill_ev[OBSERVER_LIMIT];
    int filled = 0;
    for (; filled < OBSERVER_LIMIT - 4; filled++) {
        fill_ev[filled] = SysCreateEvent();
        if (Bind(EVENT_TASK, fill_ev[filled], w->task, 7) != ZUZU_OK)
            break;
    }
    CheckEq(filled, OBSERVER_LIMIT - 4, "the table takes observers up to its limit");
    CheckEq(Bind(EVENT_TASK, e[4], w->task, 6), ERR_NOMEM,
            "one distinct event past the limit -> NOMEM (table full)");
    for (int i = 0; i < filled; i++)
        SysCloseHandle(fill_ev[i]);
    CheckEq(WaitOn(e[4], TIMEOUT_POLL).r0, ERR_TIMEOUT, "the rejected event was never attached");
    CheckEq(WaitOn(w->task, 20).r0, ERR_TIMEOUT, "(the task is still running)");
    CheckEq((int32_t)PollBits(e[0]), 1 << 3, "observer 1 fires on the retargeted bit only");
    CheckEq((int32_t)PollBits(e[1]), 1 << 5, "observer 2 fires");
    CheckEq((int32_t)PollBits(e[2]), 1 << 1, "observer 3 fires");
    CheckEq((int32_t)PollBits(e[3]), 1 << 4, "observer 4 fires");
    CheckEq(WorkerJoin(w), 3, "the observed task exited with its status");

    /* A bind on a task that is already dead signals only the new observer. */
    Worker *d = WorkerStart(SleepThenExit3, (void *)(uintptr_t)0);
    CheckEq(Bind(EVENT_TASK, e[0], d->task, 0), ZUZU_OK, "observer attached before the exit");
    CheckEq((int32_t)PollBits(e[0]), 1 << 0, "and it fired");
    CheckEq(Bind(EVENT_TASK, e[5], d->task, 7), ZUZU_OK, "late bind on a dead task OK");
    CheckEq((int32_t)PollBits(e[5]), 1 << 7, "late observer is signalled immediately");
    CheckEq(WaitOn(e[0], TIMEOUT_POLL).r0, ERR_TIMEOUT, "earlier observers are not notified again");
    WorkerJoin(d);

    /* Ports */
    Handle port = SysCreatePort();
    CheckEq(Bind(EVENT_PORT, e[0], port, 1), ZUZU_OK, "observer 1 on a port");
    CheckEq(Bind(EVENT_PORT, e[1], port, 2), ZUZU_OK, "observer 2 on the same port");
    CallerJob cj = {.port = port, .op = OP_ECHO};
    Worker *cw = WorkerStart(CallOnce, &cj);
    CheckEq((int32_t)(PollBits(e[0]) & (1u << 1)), 1 << 1,
            "a queued caller fires the first port observer");
    CheckEq((int32_t)(PollBits(e[1]) & (1u << 2)), 1 << 2, "and the second");
    FormatToPortWait(WaitOn(port, 1000));
    Reply(0, -1);
    WorkerJoin(cw);
    CheckEq(Bind(EVENT_PORT, e[2], port, 3), ZUZU_OK, "third port observer");
    SysCloseHandle(port);

    /* Spaces */
    Kitten k;
    KittenCreate(&k, kCodeQuit42, sizeof(kCodeQuit42));
    CheckEq(Bind(EVENT_SPACE, e[3], k.space, 4), ZUZU_OK, "observer 1 on a space");
    CheckEq(Bind(EVENT_SPACE, e[4], k.space, 5), ZUZU_OK, "observer 2 on the same space");
    KittenStart(&k, 0, 0);
    CheckEq((int32_t)PollBits(e[3]), 1 << 4, "the space going hollow fires the first observer");
    CheckEq((int32_t)(PollBits(e[4]) & (1u << 5)), 1 << 5, "and the second");
    KittenFree(&k);

    for (int i = 0; i < 6; i++)
        SysCloseHandle(e[i]);
}

/* ---------------- 6. tasks (same Space) ---------------- */

static atomic_int g_flag;

static int32_t ExitWith42(void *p)
{
    (void)p;
    return 42;
}

static int32_t SleepForever(void *p)
{
    (void)p;
    for (;;)
        Sleep(1000);
    return 0;
}

static int32_t ArgToExit(void *p) { return (int32_t)(uintptr_t)p; }

static int32_t PriorityWorker(void *p)
{
    (void)p;
    int bad = 0;
    bad += SetTaskPriority(-1, 3) != ZUZU_OK;
    bad += SetTaskPriority(-1, 7) != ZUZU_OK;
    bad += SetTaskPriority(-1, 8) != ERR_NOPERM;
    bad += SetTaskMaxPriority(-1, 4) != ZUZU_OK;
    bad += SetTaskPriority(-1, 5) != ERR_NOPERM;
    bad += SetTaskMaxPriority(-1, 6) != ERR_NOPERM;
    bad += SetTaskPriority(-1, 4) != ZUZU_OK;
    return bad;
}

static void TestTasks(void)
{
    BeginSection("tasks");

    Worker *w = WorkerStart(ExitWith42, NULL);
    Check(w != NULL, "CreateTask + StartTask OK");
    TaskWaitResult tw = FormatToTaskWait(WaitOn(w->task, 2000));
    CheckEq(tw.status, ZUZU_OK, "WaitOn(task) returns once the task exits");
    CheckEq(tw.outcome, TASK_EXITED, "outcome is EXITED");
    CheckEq(tw.value, 42, "exit status is carried through");
    tw = FormatToTaskWait(WaitOn(w->task, TIMEOUT_POLL));
    CheckEq(tw.value, 42, "waiting on an already-dead task returns immediately");
    CheckEq(QueryHandle(w->task, QUERY_STATUS).r1, 42, "Query(status) reports the exit status");
    CheckEq(QueryHandle(w->task, QUERY_TYPE).r1, ZH_TASK, "task handle reports type TASK");
    /* Regression: killing a task that already exited used to TaskDestroy it a
     * second time, and the last handle close then freed it while it was still
     * queued for reaping (SchedConsumeDestroyQueue faulted). */
    CheckEq(KillTask(w->task), ZUZU_OK, "killing a dead task is harmless");
    CheckEq(KillTask(w->task), ZUZU_OK, "killing a dead task twice is harmless");
    WorkerJoin(w);

    w = WorkerStart(ArgToExit, (void *)(uintptr_t)1234);
    CheckEq(WorkerJoin(w), 1234, "StartTask passes r0 to the entry function");

    Handle t = CreateTask(-1);
    Check(t >= 0, "CreateTask(-1) creates a task in the caller's Space");
    uint8_t *stack = MapAnonMem(WORKER_STACK, 0, PROT_RW);
    CheckEq(StartTask(t, (void *)SleepForever, stack + WORKER_STACK, 0, 0), ZUZU_OK,
            "StartTask OK");
    CheckEq(StartTask(t, (void *)SleepForever, stack + WORKER_STACK, 0, 0), ERR_BUSY,
            "StartTask on a running task -> BUSY");
    CheckEq(WaitOn(t, 40).r0, ERR_TIMEOUT, "WaitOn(task) with a timeout while it runs -> TIMEOUT");
    CheckEq(WaitOn(t, 0).r0, ERR_TIMEOUT, "polling a running task -> TIMEOUT");

    Handle ev = SysCreateEvent();
    CheckEq(Bind(EVENT_TASK, ev, t, 5), ZUZU_OK, "Bind(task) OK");
    CheckEq(KillTask(t), ZUZU_OK, "KillTask OK");
    EventWaitResult er = FormatToEventWait(WaitOn(ev, 1000));
    CheckEq(er.status, ZUZU_OK, "task exit raises the bound event");
    CheckEq((int32_t)er.bits, 1 << 5, "the bound task bit");
    tw = FormatToTaskWait(WaitOn(t, TIMEOUT_POLL));
    CheckEq(tw.outcome, TASK_EXITED, "killed task reports EXITED");
    CheckEq(tw.value, ERR_DEAD, "killed task's status is DEAD");
    SysCloseHandle(ev);
    SysCloseHandle(t);
    UnmapMem(stack);

    CheckEq(KillTask(-1), ERR_BADARG, "KillTask(-1) is not a thing");
    Handle me = SysCreateEvent();
    CheckEq(KillTask(me), ERR_BADTYPE, "KillTask(event) -> BADTYPE");
    CheckEq(KillTask(5000), ERR_BADHANDLE, "KillTask(invalid) -> BADHANDLE");
    CheckEq(StartTask(me, 0, 0, 0, 0), ERR_BADTYPE, "StartTask(event) -> BADTYPE");
    SvcResult no_cntl = SysDuplicateHandle(me, PERM_WAIT, MARKER_NONE);
    SysCloseHandle((Handle)no_cntl.r1);
    SysCloseHandle(me);

    Handle self_task = CreateTask(-1);
    SvcResult no_ctl = SysDuplicateHandle(self_task, PERM_WAIT, MARKER_NONE);
    CheckEq(KillTask((Handle)no_ctl.r1), ERR_NOPERM, "KillTask without PERM_CNTL -> NOPERM");
    CheckEq(WaitOn(self_task, 0).r0, ERR_TIMEOUT, "an unstarted (frozen) task is not dead");
    CheckEq(ResumeTask(self_task), ERR_BADARG, "Resume on a task that has not faulted -> BADARG");
    CheckEq(SuspendTask(self_task), ERR_BADARG, "Suspend on an unstarted task -> BADARG");
    CheckEq(SetTaskTimeSlice(self_task, 30000), ZUZU_OK, "SetTimeSlice OK");
    CheckEq(SetTaskPriority(self_task, 2), ZUZU_OK, "SetPriority on another task OK");
    CheckEq(SetTaskPriority(self_task, 9), ERR_NOPERM, "SetPriority above max -> NOPERM");
    CheckEq(ArchInvokeSvc(SVC_MANAGETASK, self_task, INVALID_VERB, 0, 0), ERR_BADARG,
            "invalid ManageTask verb -> BADARG");
    CheckEq(ArchInvokeSvc(SVC_MANAGETASK, -1, MNGTASK_KILL, 0, 0), ERR_BADARG,
            "task-less verbs are limited to priority/slice");
    SysCloseHandle((Handle)no_ctl.r1);
    SysCloseHandle(self_task);

    Worker *pw = WorkerStart(PriorityWorker, NULL);
    CheckEq(WorkerJoin(pw), 0, "priority rules: can lower but never raise past max_prio");
    CheckEq(SetTaskPriority(-1, 1), ZUZU_OK, "SetPriority(-1) on the caller OK");
    CheckEq(SetTaskTimeSlice(-1, 50000), ZUZU_OK, "SetTimeSlice(-1) OK");
    CheckEq(SetTaskTimeSlice(-1, TIMESLICE_MIN_US - 1), ERR_BADARG,
            "timeslice below min -> BADARG");
    CheckEq(SetTaskTimeSlice(-1, TIMESLICE_MAX_US + 1), ERR_BADARG,
            "timeslice above max -> BADARG");

    /* Many short-lived threads: slots and stacks are recycled. */
    int ok = 0;
    for (int i = 0; i < 20; i++) {
        Worker *s = WorkerStart(ArgToExit, (void *)(uintptr_t)i);
        if (s && WorkerJoin(s) == i)
            ok++;
    }
    CheckEq(ok, 20, "20 sequential thread create/join cycles");
    atomic_store(&g_flag, 0);
}

/* ---------------- 7. spaces and faults ---------------- */

static void TestSpaces(void)
{
    BeginSection("spaces and faults");

    /* Normal exit */
    Kitten k;
    CheckEq(KittenCreate(&k, kCodeQuit42, sizeof(kCodeQuit42)), ZUZU_OK,
            "build a kitten that exits with 42");
    CheckEq(QueryHandle(k.space, QUERY_TYPE).r1, ZH_SPACE, "space handle reports type SPACE");
    Handle ev = SysCreateEvent();
    CheckEq(Bind(EVENT_SPACE, ev, k.space, 4), ZUZU_OK, "Bind(space) OK");
    CheckEq(Bind(EVENT_TASK, ev, k.task, 6), ZUZU_OK, "Bind(task) OK");
    CheckEq(WaitOn(k.space, TIMEOUT_POLL).r0, ERR_TIMEOUT,
            "a Space with an unstarted task is not hollow");
    CheckEq(KittenStart(&k, 0, 0), ZUZU_OK, "start the kitten");
    SpaceWaitResult sw = FormatToSpaceWait(WaitOn(k.space, 2000));
    CheckEq(sw.status, ZUZU_OK, "WaitOn(space) returns when the last task exits");
    CheckEq(sw.exit_status, 42, "Space exit status is the last task's");
    sw = FormatToSpaceWait(WaitOn(k.space, TIMEOUT_POLL));
    CheckEq(sw.exit_status, 42, "waiting on a hollow Space returns immediately");
    CheckEq(QueryHandle(k.space, QUERY_STATUS).r1, 42, "Query(status) on the Space");
    EventWaitResult er = FormatToEventWait(WaitOn(ev, 1000));
    CheckEq((int32_t)er.bits, (1 << 4) | (1 << 6), "task and space binds both raised their bits");
    KittenFree(&k);
    SysCloseHandle(ev);

    /* Ancestry: a Space may not close or destroy a handle to itself or to a
     * Space that created it; a sibling is fair game. */
    const uint32_t *self_code[2] = {kCodeCloseHandle, kCodeDestroyHandle};
    for (int i = 0; i < 2; i++) {
        Kitten s;
        KittenCreate(&s, self_code[i], sizeof(kCodeCloseHandle));
        SvcResult g = SysGrantHandle(s.space, s.space, PERM_ALL);
        CheckEq((Err)g.r0, ZUZU_OK, "grant a Space a handle to itself");
        KittenStart(&s, g.r1, 0);
        TaskWaitResult sw_self = FormatToTaskWait(WaitOn(s.task, 2000));
        CheckEq(sw_self.value, ERR_BADARG,
                i ? "a Space cannot destroy a handle to itself"
                  : "a Space cannot close a handle to itself");
        KittenFree(&s);
    }
    Kitten a, b;
    KittenCreate(&a, kCodeLoop, sizeof(kCodeLoop));
    KittenCreate(&b, kCodeCloseHandle, sizeof(kCodeCloseHandle));
    SvcResult sib = SysGrantHandle(a.space, b.space, PERM_ALL);
    CheckEq((Err)sib.r0, ZUZU_OK, "grant a Space a handle to its sibling");
    KittenStart(&b, sib.r1, 0);
    TaskWaitResult sib_tw = FormatToTaskWait(WaitOn(b.task, 2000));
    CheckEq(sib_tw.value, ZUZU_OK, "a Space may close a handle to its sibling");
    KittenFree(&b);
    KittenFree(&a);

    /* Registers and kill */
    CheckEq(KittenCreate(&k, kCodeLoop, sizeof(kCodeLoop)), ZUZU_OK, "build a spinning kitten");
    CheckEq(KittenStart(&k, 0x1234, 0x5678), ZUZU_OK, "start it with r0/r1 arguments");
    TaskRegs regs;
    CheckEq(GetTaskRegs(k.task, &regs), ERR_BUSY, "GetRegs on a running task -> BUSY");
    CheckEq(SuspendTask(k.task), ZUZU_OK, "suspend it to inspect it");
    CheckEq(GetTaskRegs(k.task, &regs), ZUZU_OK, "GetRegs OK");
    CheckEq(regs.gp[0], 0x1234, "r0 holds the first start argument");
    CheckEq(regs.gp[1], 0x5678, "r1 holds the second start argument");
    regs.gp[0] = 0xCAFE;
    CheckEq(SetTaskRegs(k.task, &regs), ZUZU_OK, "SetRegs OK");
    TaskRegs back;
    GetTaskRegs(k.task, &back);
    CheckEq(back.gp[0], 0xCAFE, "SetRegs is visible to GetRegs");
    CheckEq(ResumeTask(k.task), ZUZU_OK, "resume it");
    CheckEq(WaitOn(k.space, 40).r0, ERR_TIMEOUT, "a running kitten is not hollow");
    CheckEq(KillTask(k.task), ZUZU_OK, "KillTask on a running task in another Space");
    sw = FormatToSpaceWait(WaitOn(k.space, 2000));
    CheckEq(sw.status, ZUZU_OK, "the killed kitten's Space becomes hollow");
    CheckEq(sw.exit_status, ERR_DEAD, "its exit status is DEAD");
    KittenFree(&k);

    /* Faults */
    struct {
        const uint32_t *code;
        size_t bytes;
        int32_t reason;
        const char *name;
    } faults[] = {
        {kCodeFaultData, sizeof(kCodeFaultData), KILLED_FAULT_DATA, "data abort"},
        {kCodeFaultPrefetch, sizeof(kCodeFaultPrefetch), KILLED_FAULT_PREFETCH, "prefetch abort"},
        {kCodeFaultUndef, sizeof(kCodeFaultUndef), KILLED_FAULT_UNDEF, "undefined instruction"},
    };
    for (unsigned i = 0; i < sizeof(faults) / sizeof(faults[0]); i++) {
        CheckEq(KittenCreate(&k, faults[i].code, faults[i].bytes), ZUZU_OK,
                "build a faulting kitten");
        Handle fev = SysCreateEvent();
        Bind(EVENT_TASK, fev, k.task, 3);
        KittenStart(&k, 0, 0);
        TaskWaitResult tw = FormatToTaskWait(WaitOn(k.task, 2000));
        CheckEq(tw.status, ZUZU_OK, faults[i].name);
        CheckEq(tw.outcome, TASK_FAULTED, "WaitOn(task) reports FAULTED");
        CheckEq(tw.value, faults[i].reason, "the fault reason identifies the exception");
        EventWaitResult fr = FormatToEventWait(WaitOn(fev, 500));
        CheckEq((int32_t)fr.bits, 1 << 3, "a fault raises the task's bound event");
        CheckEq(WaitOn(k.space, 50).r0, ERR_TIMEOUT,
                "a faulted task keeps its Space alive (frozen)");
        tw = FormatToTaskWait(WaitOn(k.task, TIMEOUT_POLL));
        CheckEq(tw.outcome, TASK_FAULTED, "waiting after the fault still reports FAULTED");
        CheckEq(KillTask(k.task), ZUZU_OK, "KillTask on a faulted task");
        sw = FormatToSpaceWait(WaitOn(k.space, 2000));
        CheckEq(sw.exit_status, ERR_DEAD, "killing a faulted task empties its Space");
        SysCloseHandle(fev);
        KittenFree(&k);
    }

    /* Fix up and resume */
    CheckEq(KittenCreate(&k, kCodeLoadThenQuit7, sizeof(kCodeLoadThenQuit7)), ZUZU_OK,
            "build a resumable kitten");
    KittenStart(&k, 0, 0);
    TaskWaitResult tw = FormatToTaskWait(WaitOn(k.task, 2000));
    CheckEq(tw.outcome, TASK_FAULTED, "it faults loading from address 0");
    CheckEq(GetTaskRegs(k.task, &regs), ZUZU_OK, "GetRegs on a faulted task OK");
    CheckEq(regs.gp[0], 0, "r0 holds the bad address");
    regs.gp[0] = USER_SYSPAGE_VA;
    CheckEq(SetTaskRegs(k.task, &regs), ZUZU_OK, "patch r0 to a readable address");
    CheckEq(ResumeTask(k.task), ZUZU_OK, "ResumeTask OK");
    sw = FormatToSpaceWait(WaitOn(k.space, 2000));
    CheckEq(sw.status, ZUZU_OK, "the resumed kitten runs on");
    CheckEq(sw.exit_status, 7, "and exits through the instructions after the fault");
    CheckEq(ResumeTask(k.task), ERR_BADARG, "Resume on a task that is no longer faulted -> BADARG");
    KittenFree(&k);

    Handle sp = CreateSpace("zz-inject");
    SvcResult weak = SysDuplicateHandle(sp, PERM_WAIT, MARKER_NONE);
    CheckEq(CreateTask((Handle)weak.r1), ERR_NOPERM,
            "CreateTask without PERM_CNTL on the Space -> NOPERM");
    SysCloseHandle((Handle)weak.r1);
    Handle task = CreateTask(sp);
    Check(task >= 0, "CreateTask in a kitten Space OK");
    SysCloseHandle(task);
    CheckEq(DestroyHandle(sp), ZUZU_OK, "Destroy(space) OK");
    CheckEq(QueryHandle(sp, QUERY_TYPE).r0, ERR_BADHANDLE, "the Space handle is gone");

    CheckEq(CreateTask(-2), ERR_BADHANDLE, "CreateTask(invalid space) -> BADHANDLE");
    Handle pt = SysCreatePort();
    CheckEq(CreateTask(pt), ERR_BADTYPE, "CreateTask(port) -> BADTYPE");
    SysCloseHandle(pt);
    CheckEq(ArchInvokeSvc(SVC_CREATE, OBJECT_CODE_COUNT, 0, 0, 0), ERR_BADARG,
            "Create(unknown object type) -> BADARG");
    CheckEq(ArchInvokeSvc(SVC_CREATE, OBJECT_SPACE, (Register)0xC0000000u, 4, 0), ERR_BADPTR,
            "CreateSpace(kernel name pointer) -> BADPTR");
    Handle longname =
        CreateSpace("a-very-long-space-name-that-is-well-past-the-32-byte-name-field");
    Check(longname >= 0, "an over-long Space name is truncated, not rejected");
    DestroyHandle(longname);
}

/* ---------------- 7b. InjectMemObj ---------------- */

static void TestInjectObj(void)
{
    BeginSection("injectobj");

    Handle obj = CreateMem(1, 0);
    Check(obj >= 0, "CreateMem(1)");
    uint8_t *w = MapMem(obj, 0, PROT_RW);
    Check(!IsErrPtr(w), "map the object to fill it");
    memset(w, 0, 4096);
    memcpy(w, kCodeQuit42, sizeof(kCodeQuit42));

    Handle sp = CreateSpace("zz-injectobj");
    CheckEq(InjectMemObj(sp, obj, USER_ELF_BASE + 1, 0, 4096, PROT_READ), ERR_BADARG,
            "unaligned destination -> BADARG");
    CheckEq(InjectMemObj(sp, obj, USER_ELF_BASE, 1, 4096, PROT_READ), ERR_BADARG,
            "unaligned offset -> BADARG");
    CheckEq(InjectMemObj(sp, obj, USER_ELF_BASE, 0, 0, PROT_READ), ERR_BADARG,
            "zero length -> BADARG");
    CheckEq(InjectMemObj(sp, obj, USER_ELF_BASE, 0, 100, PROT_READ), ERR_BADARG,
            "length not page-aligned -> BADARG");
    CheckEq(InjectMemObj(sp, obj, USER_ELF_BASE, 0, 4096, PROT_WRITE | PROT_EXEC), ERR_BADARG,
            "W+X -> BADARG");
    CheckEq(InjectMemObj(sp, obj, USER_ELF_BASE, 0, 4096, (MemProt)8), ERR_BADARG,
            "unknown prot bits -> BADARG");
    CheckEq(InjectMemObj(sp, obj, 0x80000000u, 0, 4096, PROT_READ), ERR_BADARG,
            "destination in kernel space -> BADARG");
    CheckEq(InjectMemObj(sp, obj, USER_ELF_BASE, 4096, 4096, PROT_READ), ERR_BADARG,
            "offset past the end of the object -> BADARG");
    CheckEq(InjectMemObj(sp, obj, USER_ELF_BASE, 0, 8192, PROT_READ), ERR_BADARG,
            "length past the end of the object -> BADARG");
    CheckEq(InjectMemObj(-2, obj, USER_ELF_BASE, 0, 4096, PROT_READ), ERR_BADHANDLE,
            "invalid space -> BADHANDLE");
    CheckEq(InjectMemObj(sp, -2, USER_ELF_BASE, 0, 4096, PROT_READ), ERR_BADHANDLE,
            "invalid object -> BADHANDLE");
    Handle evt = SysCreateEvent();
    CheckEq(InjectMemObj(sp, evt, USER_ELF_BASE, 0, 4096, PROT_READ), ERR_BADTYPE,
            "event as the object -> BADTYPE");
    SysCloseHandle(evt);
    SvcResult weak_obj = SysDuplicateHandle(obj, PERM_WAIT, MARKER_NONE);
    CheckEq(InjectMemObj(sp, (Handle)weak_obj.r1, USER_ELF_BASE, 0, 4096, PROT_READ), ERR_NOPERM,
            "object without PERM_MAP -> NOPERM");
    SysCloseHandle((Handle)weak_obj.r1);
    SvcResult weak_sp = SysDuplicateHandle(sp, PERM_WAIT, MARKER_NONE);
    CheckEq(InjectMemObj((Handle)weak_sp.r1, obj, USER_ELF_BASE, 0, 4096, PROT_READ), ERR_NOPERM,
            "space without PERM_CNTL -> NOPERM");
    SysCloseHandle((Handle)weak_sp.r1);
    Handle uncached = CreateMem(1, MEM_CONTIG | MEM_UNCACHED);
    CheckEq(InjectMemObj(sp, uncached, 0x60000000u, 0, 4096, PROT_READ), ERR_BADARG,
            "injecting uncached memory -> BADARG");
    SysCloseHandle(uncached);

    CheckEq(InjectMemObj(sp, HANDLE_ANON, 0x40000000u, 0, 8192, PROT_RW), ZUZU_OK,
            "HANDLE_ANON reserves a demand-zero region");
    CheckEq(InjectMemObj(sp, HANDLE_ANON, 0x40000000u, 0, 4096, PROT_RW), ERR_NOMEM,
            "overlapping an existing region -> NOMEM");
    CheckEq(InjectMemObj(sp, obj, USER_ELF_BASE, 0, 4096, PROT_READ | PROT_EXEC), ZUZU_OK,
            "map the object as code");
    CheckEq(InjectMemObj(sp, obj, USER_ELF_BASE, 0, 4096, PROT_READ), ERR_NOMEM,
            "mapping it again over itself -> NOMEM");

    Handle task = CreateTask(sp);
    Check(task >= 0, "CreateTask in the space");
    CheckEq(InjectMemObj(sp, HANDLE_ANON, 0x50000000u, 0, 4096, PROT_RW), ERR_BUSY,
            "mapping once a task exists -> BUSY");

    CheckEq(SysCloseHandle(obj), ZUZU_OK, "close the parent's handle while the child maps it");
    CheckEq(StartTask(task, (void *)USER_ELF_BASE, (void *)USR_SP, 0, 0), ZUZU_OK,
            "start the task");
    SpaceWaitResult sw = FormatToSpaceWait(WaitOn(sp, 2000));
    CheckEq(sw.status, ZUZU_OK, "the space finishes");
    CheckEq(sw.exit_status, 42, "the code mapped from the object ran");

    SysCloseHandle(task);
    CheckEq(DestroyHandle(sp), ZUZU_OK, "destroy the space");
}

/* ---------------- 7b. DMA mappings ---------------- */

static Handle RequestAnyDevice(void)
{
    static const char *const kCompats[] = {"arm,pl111", "arm,pl011", "arm,pl181",
                                           "brcm,bcm2711-emmc2"};
    Device dev;
    Err rc = OpenDevice(&dev, kCompats, sizeof(kCompats) / sizeof(kCompats[0]));
    if (rc != ZUZU_OK)
        return rc;
    UnmapMem((void *)(uintptr_t)dev.regs);
    return dev.handle;
}

static void TestDma(void)
{
    BeginSection("dma");

    Handle dev = RequestAnyDevice();
    if (dev < 0) {
        UserspaceDebugLog("zztest: no device (%d), skipping dma", (int)dev);
        return;
    }

    Handle buf = CreateMem(4, MEM_CONTIG);
    Check(buf >= 0, "CreateMem(4, MEM_CONTIG) for DMA");
    Handle plain = CreateMem(4, 0);

    DmaMapResult r = MapDma(dev, buf, 0, 16384, DMA_TO_DEVICE);
    CheckEq(r.status, ZUZU_OK, "MapDma(contig buffer) OK");
    Check(r.bus_addr != 0 && (r.bus_addr % 4096) == 0, "MapDma returns a page-aligned bus address");
    Check(r.id != 0, "MapDma returns a nonzero mapping id");
    CheckEq(UnmapDma(dev, r.id + 1000), ERR_NOENT, "UnmapDma(unknown id) -> NOENT");
    CheckEq(UnmapDma(dev, r.id), ZUZU_OK, "UnmapDma OK");
    CheckEq(UnmapDma(dev, r.id), ERR_NOENT, "UnmapDma twice -> NOENT");

    DmaMapResult s = MapDma(dev, buf, 0, 16384, DMA_BIDIRECTIONAL);
    CheckEq(s.status, ZUZU_OK, "MapDma for sync checks");
    CheckEq(SyncDma(dev, s.bus_addr, 16384, DMA_SYNC_FOR_DEVICE), ZUZU_OK,
            "SyncDma(whole range, for device) OK");
    CheckEq(SyncDma(dev, s.bus_addr, 16384, DMA_SYNC_FOR_CPU), ZUZU_OK,
            "SyncDma(whole range, for cpu) OK");
    CheckEq(SyncDma(dev, s.bus_addr + 4096 + DMA_ALIGN, DMA_ALIGN, DMA_SYNC_FOR_DEVICE), ZUZU_OK,
            "SyncDma(one cache line, for device) OK");
    CheckEq(SyncDma(dev, s.bus_addr + 4096 + DMA_ALIGN, DMA_ALIGN, DMA_SYNC_FOR_CPU), ZUZU_OK,
            "SyncDma(one cache line, for cpu) OK");
    CheckEq(SyncDma(dev, s.bus_addr + 16384 - DMA_ALIGN, DMA_ALIGN, DMA_SYNC_FOR_CPU), ZUZU_OK,
            "SyncDma(last cache line) OK");
    CheckEq(SyncDma(dev, s.bus_addr + 32, DMA_ALIGN, DMA_SYNC_FOR_DEVICE), ERR_BADARG,
            "SyncDma(unaligned start) -> BADARG");
    CheckEq(SyncDma(dev, s.bus_addr, 100, DMA_SYNC_FOR_DEVICE), ERR_BADARG,
            "SyncDma(unaligned length) -> BADARG");
    CheckEq(SyncDma(dev, s.bus_addr, 0, DMA_SYNC_FOR_DEVICE), ERR_BADARG,
            "SyncDma(len 0) -> BADARG");
    CheckEq(SyncDma(dev, s.bus_addr + 16384 - DMA_ALIGN, 2 * DMA_ALIGN, DMA_SYNC_FOR_CPU),
            ERR_NOENT, "SyncDma(range past the mapping) -> NOENT");
    CheckEq(SyncDma(dev, s.bus_addr, 16384 + DMA_ALIGN, DMA_SYNC_FOR_CPU), ERR_NOENT,
            "SyncDma(longer than the mapping) -> NOENT");
    CheckEq(SyncDma(dev, s.bus_addr + 16384, DMA_ALIGN, DMA_SYNC_FOR_CPU), ERR_NOENT,
            "SyncDma(just past the mapping) -> NOENT");
    CheckEq(SyncDma(buf, s.bus_addr, DMA_ALIGN, DMA_SYNC_FOR_CPU), ERR_BADTYPE,
            "SyncDma(shm object as the device) -> BADTYPE");
    CheckEq(UnmapDma(dev, s.id), ZUZU_OK, "UnmapDma after sync checks");
    CheckEq(SyncDma(dev, s.bus_addr, DMA_ALIGN, DMA_SYNC_FOR_CPU), ERR_NOENT,
            "SyncDma after UnmapDma -> NOENT");

    const size_t big_pages = 160;
    const size_t big_len = big_pages * 4096;
    const size_t half = big_len / 2;
    Handle big = CreateMem(big_pages, MEM_CONTIG);
    Check(big >= 0, "CreateMem(160, MEM_CONTIG) for chunked sync");
    DmaMapResult b = MapDma(dev, big, 0, big_len, DMA_BIDIRECTIONAL);
    CheckEq(b.status, ZUZU_OK, "MapDma(160 pages) OK");
    CheckEq(SyncDma(dev, b.bus_addr, big_len, DMA_SYNC_FOR_DEVICE), ZUZU_OK,
            "SyncDma(160 pages, for device) restarts to completion");
    CheckEq(SyncDma(dev, b.bus_addr, big_len, DMA_SYNC_FOR_CPU), ZUZU_OK,
            "SyncDma(160 pages, for cpu) restarts to completion");
    CheckEq(SyncDma(dev, b.bus_addr + 4096, big_len - 4096, DMA_SYNC_FOR_CPU), ZUZU_OK,
            "SyncDma(offset multi-chunk range ending at the mapping end) OK");
    CheckEq(SyncDma(dev, b.bus_addr, big_len + 4096, DMA_SYNC_FOR_DEVICE), ERR_NOENT,
            "SyncDma(multi-chunk range one page past the mapping) -> NOENT");
    CheckEq(UnmapDma(dev, b.id), ZUZU_OK, "UnmapDma(160 pages)");

    DmaMapResult lo = MapDma(dev, big, 0, half, DMA_BIDIRECTIONAL);
    DmaMapResult hi = MapDma(dev, big, half, half, DMA_BIDIRECTIONAL);
    CheckEq(lo.status | hi.status, ZUZU_OK, "MapDma two adjacent halves");
    CheckEq((int32_t)hi.bus_addr, (int32_t)(lo.bus_addr + half),
            "the halves are adjacent on the bus");
    CheckEq(SyncDma(dev, lo.bus_addr, big_len, DMA_SYNC_FOR_DEVICE), ERR_NOENT,
            "SyncDma spanning two adjacent mappings -> NOENT");
    CheckEq(SyncDma(dev, hi.bus_addr, half, DMA_SYNC_FOR_CPU), ZUZU_OK,
            "SyncDma(whole upper half) OK");
    CheckEq(UnmapDma(dev, lo.id), ZUZU_OK, "UnmapDma(lower half)");
    CheckEq(UnmapDma(dev, hi.id), ZUZU_OK, "UnmapDma(upper half)");
    SysCloseHandle(big);

    int32_t dma_base = QueryHandle(dev, QUERY_DMA_COUNT).r1;
    DmaMapResult q = MapDma(dev, buf, 4096, 8192, DMA_FROM_DEVICE);
    CheckEq(q.status, ZUZU_OK, "MapDma for query checks");
    CheckEq(QueryHandle(dev, QUERY_DMA_COUNT).r1, dma_base + 1,
            "QUERY_DMA_COUNT counts the mapping");
    CheckEq((int32_t)QueryHandleAt(dev, QUERY_DMA_ID, 0).r1, (int32_t)q.id,
            "QUERY_DMA_ID lists the newest mapping first");
    CheckEq((int32_t)QueryHandleAt(dev, QUERY_DMA_BUS, q.id).r1, (int32_t)q.bus_addr,
            "QUERY_DMA_BUS returns the bus address");
    CheckEq(QueryHandleAt(dev, QUERY_DMA_LEN, q.id).r1, 8192, "QUERY_DMA_LEN returns the length");
    CheckEq(QueryHandleAt(dev, QUERY_DMA_DIR, q.id).r1, DMA_FROM_DEVICE,
            "QUERY_DMA_DIR returns the direction");
    CheckEq(QueryHandleAt(dev, QUERY_DMA_ID, (size_t)dma_base + 1).r0, ERR_NOENT,
            "QUERY_DMA_ID past the last mapping -> NOENT");
    CheckEq(QueryHandleAt(dev, QUERY_DMA_BUS, q.id + 1000).r0, ERR_NOENT,
            "QUERY_DMA_BUS with an unknown id -> NOENT");

    DmaMapResult q2 = MapDma(dev, buf, 0, 4096, DMA_TO_DEVICE);
    Check(q2.id != q.id, "mapping ids are unique");
    CheckEq((int32_t)QueryHandleAt(dev, QUERY_DMA_ID, 0).r1, (int32_t)q2.id,
            "a newer mapping is listed first");
    CheckEq(UnmapDma(dev, q2.id), ZUZU_OK, "UnmapDma by id leaves the other mapping alone");
    CheckEq(QueryHandleAt(dev, QUERY_DMA_LEN, q.id).r1, 8192, "the older mapping survives");

    Handle adopted = AdoptDma(dev, q.id);
    Check(adopted >= 0, "AdoptDma returns a handle");
    CheckEq(QueryHandle(adopted, QUERY_TYPE).r1, ZH_MEM, "the adopted handle is a mem handle");
    CheckEq(QueryHandle(adopted, QUERY_SIZE).r1, 4 * 4096, "it is the whole buffer");
    uint8_t *orig_map = MapMem(buf, 0, PROT_RW);
    uint8_t *adopt_map = MapMem(adopted, 0, PROT_RW);
    Check(!IsErrPtr(orig_map) && !IsErrPtr(adopt_map), "both handles map");
    if (!IsErrPtr(orig_map) && !IsErrPtr(adopt_map)) {
        ((volatile uint8_t *)orig_map)[5000] = 0xA5;
        CheckEq(((volatile uint8_t *)adopt_map)[5000], 0xA5,
                "the adopted handle sees the same pages");
        UnmapMem(adopt_map);
        UnmapMem(orig_map);
    }
    SysCloseHandle(adopted);

    CheckEq(AdoptDma(dev, q.id + 1000), ERR_NOENT, "AdoptDma(unknown id) -> NOENT");
    CheckEq(AdoptDma(buf, q.id), ERR_BADTYPE, "AdoptDma(shm object as the device) -> BADTYPE");
    CheckEq(QueryHandle(buf, QUERY_DMA_COUNT).r0, ERR_BADTYPE,
            "QUERY_DMA_COUNT on a shm object -> BADTYPE");
    SvcResult no_map_dev = SysDuplicateHandle(dev, PERM_WAIT, MARKER_NONE);
    CheckEq(AdoptDma((Handle)no_map_dev.r1, q.id), ERR_NOPERM,
            "AdoptDma without PERM_MAP -> NOPERM");
    CheckEq(QueryHandleAt((Handle)no_map_dev.r1, QUERY_DMA_ID, 0).r0, ERR_NOPERM,
            "QUERY_DMA_ID without PERM_MAP -> NOPERM");
    SysCloseHandle((Handle)no_map_dev.r1);
    CheckEq(UnmapDma(dev, q.id), ZUZU_OK, "UnmapDma the queried mapping");
    CheckEq(QueryHandle(dev, QUERY_DMA_COUNT).r1, dma_base, "QUERY_DMA_COUNT drops again");

    Handle unc = CreateMem(1, MEM_CONTIG | MEM_UNCACHED);
    DmaMapResult ur = MapDma(dev, unc, 0, 4096, DMA_FROM_DEVICE);
    CheckEq(ur.status, ZUZU_OK, "MapDma(uncached buffer) OK");
    CheckEq(SyncDma(dev, ur.bus_addr, 4096, DMA_SYNC_FOR_CPU), ZUZU_OK,
            "SyncDma(uncached) is a no-op OK");
    CheckEq(UnmapDma(dev, ur.id), ZUZU_OK, "UnmapDma(uncached buffer) OK");
    SysCloseHandle(unc);

    DmaMapResult part = MapDma(dev, buf, 4096, 8192, DMA_FROM_DEVICE);
    CheckEq(part.status, ZUZU_OK, "MapDma(sub-range) OK");
    CheckEq(UnmapDma(dev, part.id), ZUZU_OK, "UnmapDma(sub-range) OK");

    CheckEq(MapDma(dev, plain, 0, 4096, DMA_TO_DEVICE).status, ERR_BADTYPE,
            "MapDma(non-contig buffer) -> BADTYPE");
    CheckEq(MapDma(buf, buf, 0, 4096, DMA_TO_DEVICE).status, ERR_BADTYPE,
            "MapDma(shm object as the device) -> BADTYPE");
    CheckEq(MapDma(dev, dev, 0, 4096, DMA_TO_DEVICE).status, ERR_BADTYPE,
            "MapDma(device object as the buffer) -> BADTYPE");
    CheckEq(UnmapDma(buf, 1), ERR_BADTYPE, "UnmapDma(shm object as the device) -> BADTYPE");
    Handle ev = SysCreateEvent();
    CheckEq(MapDma(ev, buf, 0, 4096, DMA_TO_DEVICE).status, ERR_BADTYPE,
            "MapDma(event as the device) -> BADTYPE");
    SysCloseHandle(ev);
    CheckEq(MapDma(dev, 5000, 0, 4096, DMA_TO_DEVICE).status, ERR_BADHANDLE,
            "MapDma(invalid buffer handle) -> BADHANDLE");

    CheckEq(MapDma(dev, buf, 0, 4096, (DmaDir)0).status, ERR_BADARG, "MapDma(dir 0) -> BADARG");
    CheckEq(MapDma(dev, buf, 0, 4096, (DmaDir)4).status, ERR_BADARG, "MapDma(dir 4) -> BADARG");
    CheckEq(MapDma(dev, buf, 0, 0, DMA_TO_DEVICE).status, ERR_BADARG, "MapDma(len 0) -> BADARG");
    CheckEq(MapDma(dev, buf, 100, 4096, DMA_TO_DEVICE).status, ERR_BADARG,
            "MapDma(unaligned offset) -> BADARG");
    CheckEq(MapDma(dev, buf, 0, 100, DMA_TO_DEVICE).status, ERR_BADARG,
            "MapDma(unaligned length) -> BADARG");
    CheckEq(MapDma(dev, buf, 16384, 4096, DMA_TO_DEVICE).status, ERR_BADARG,
            "MapDma(offset past the end) -> BADARG");
    CheckEq(MapDma(dev, buf, 4096, 16384, DMA_TO_DEVICE).status, ERR_BADARG,
            "MapDma(range past the end) -> BADARG");

    SvcResult weak = SysDuplicateHandle(buf, PERM_WAIT, MARKER_NONE);
    CheckEq(MapDma(dev, (Handle)weak.r1, 0, 4096, DMA_TO_DEVICE).status, ERR_NOPERM,
            "MapDma(buffer without PERM_MAP) -> NOPERM");
    SysCloseHandle((Handle)weak.r1);

    SysCloseHandle(buf);
    SysCloseHandle(plain);

    /* A mapping keeps the buffer alive after its last handle closes. */
    for (int round = 0; round < 2; round++) {
        Handle warm = CreateMem(4, MEM_CONTIG);
        DmaMapResult wr = MapDma(dev, warm, 0, 16384, DMA_BIDIRECTIONAL);
        SysCloseHandle(warm);
        UnmapDma(dev, wr.id);
    }
    SleepAndSettle();
    uint32_t before = PagesFree();
    Handle pinned = CreateMem(4, MEM_CONTIG);
    DmaMapResult pr = MapDma(dev, pinned, 0, 16384, DMA_BIDIRECTIONAL);
    CheckEq(pr.status, ZUZU_OK, "MapDma for the lifetime check");
    SysCloseHandle(pinned);
    SleepAndSettle();
    CheckEq((int32_t)PagesFree(), (int32_t)before - 4,
            "closing the buffer handle keeps DMA-mapped pages");
    CheckEq(UnmapDma(dev, pr.id), ZUZU_OK, "UnmapDma the orphaned buffer");
    SleepAndSettle();
    CheckEq((int32_t)PagesFree(), (int32_t)before, "UnmapDma frees the orphaned buffer");

    SysCloseHandle(dev);
}

/* ---------------- 7c. priorities ---------------- */

#define LOG_MAX 32

static atomic_int g_log[LOG_MAX];
static atomic_int g_log_len;
static atomic_int g_stop;
static atomic_int g_done;

typedef struct {
    Handle h;
    int id;
} PrioJob;

static void LogReset(void) { atomic_store(&g_log_len, 0); }

static void LogPush(int id)
{
    int i = atomic_fetch_add(&g_log_len, 1);
    if (i < LOG_MAX)
        atomic_store(&g_log[i], id);
}

static bool LogIs(int n, const int *want)
{
    if (atomic_load(&g_log_len) != n)
        return false;
    for (int i = 0; i < n; i++)
        if (atomic_load(&g_log[i]) != want[i])
            return false;
    return true;
}

static int32_t LogOnce(void *p)
{
    LogPush((int)(uintptr_t)p);
    return 0;
}

static atomic_int g_first_ms;

static int32_t StampOnce(void *p)
{
    (void)p;
    atomic_store(&g_first_ms, (int)NowMs());
    return 0;
}

static int32_t SleepOnce(void *p)
{
    Sleep((Duration)(uintptr_t)p);
    return 0;
}

static int32_t SpinCount(void *p)
{
    atomic_int *count = p;
    while (!atomic_load(&g_stop))
        atomic_fetch_add(count, 1);
    return 0;
}

static int32_t SpinYield(void *p)
{
    atomic_int *count = p;
    while (!atomic_load(&g_stop)) {
        atomic_fetch_add(count, 1);
        Yield();
    }
    return 0;
}

static int32_t WaitThenLog(void *p)
{
    PrioJob *j = p;
    (void)WaitOn(j->h, 3000);
    LogPush(j->id);
    return 0;
}

static int32_t ServeOnceLogged(void *p)
{
    PrioJob *j = p;
    PortWaitResult r = FormatToPortWait(WaitOn(j->h, 3000));
    if (r.status != ZUZU_OK)
        return r.status;
    LogPush(j->id);
    Reply(0, -1);
    return 0;
}

static int32_t ServeThenLog(void *p)
{
    PrioJob *j = p;
    PortWaitResult r = FormatToPortWait(WaitOn(j->h, 3000));
    if (r.status != ZUZU_OK)
        return r.status;
    Reply(0, -1);
    LogPush(j->id);
    return 0;
}

typedef struct {
    Handle in;
    Handle out;
    Handle gate;
    int id;
} ChainJob;

static int32_t ChainRelay(void *p)
{
    ChainJob *j = p;
    PortWaitResult r = FormatToPortWait(WaitOn(j->in, 5000));
    if (r.status != ZUZU_OK)
        return r.status;
    uint32_t op = 1;
    memcpy(GetMessageBox(), &op, sizeof(op));
    Call(j->out, sizeof(op), -1);
    Reply(0, -1);
    return 0;
}

static int32_t GatedServer(void *p)
{
    ChainJob *j = p;
    PortWaitResult r = FormatToPortWait(WaitOn(j->in, 5000));
    if (r.status != ZUZU_OK)
        return r.status;
    if (j->gate >= 0)
        (void)WaitOn(j->gate, 5000);
    LogPush(j->id);
    Reply(0, -1);
    return 0;
}

static int32_t CallWithId(void *p)
{
    PrioJob *j = p;
    uint32_t id = (uint32_t)j->id;
    memcpy(GetMessageBox(), &id, sizeof(id));
    return Call(j->h, sizeof(id), -1).r0;
}

static int32_t CallThenDone(void *p)
{
    Err rc = CallWithId(p);
    atomic_store(&g_done, rc == ZUZU_OK ? 1 : -1);
    return rc;
}

static void TestPriorities(void)
{
    BeginSection("priorities");

    if (SetTaskPriority(-1, 6) != ZUZU_OK) {
        UserspaceDebugLog("zztest: cannot raise own priority, skipping priorities");
        return;
    }
    SetTaskTimeSlice(-1, 10000);
    SetTaskPriority(-1, 4);

    /* A higher-priority waiter preempts the signaller. */
    Handle ev = SysCreateEvent();
    PrioJob wake = {.h = ev, .id = 2};
    LogReset();
    Worker *hw = WorkerStartAt(WaitThenLog, &wake, 5);
    Check(hw != NULL, "start a priority-5 waiter");
    CheckEq(Signal(ev, 1, false), ZUZU_OK, "Signal wakes it");
    LogPush(3);
    const int preempt[] = {2, 3};
    Check(LogIs(2, preempt), "a higher-priority waiter preempts the signaller at wakeup");
    WorkerJoin(hw);
    SysCloseHandle(ev);

    /* Strict priority: a lower thread starves while a higher one is runnable. */
    atomic_store(&g_stop, 0);
    atomic_int low_count = 0;
    Worker *lw = WorkerStartAt(SpinCount, &low_count, 2);
    for (volatile int i = 0; i < 3000000; i++) {
    }
    Check(atomic_load(&low_count) == 0, "a lower-priority thread does not run while we do");
    for (int i = 0; i < 20; i++)
        Yield();
    Check(atomic_load(&low_count) == 0, "Yield never hands the CPU to a lower priority");
    Sleep(50);
    Check(atomic_load(&low_count) > 0, "it runs as soon as we block");
    atomic_store(&g_stop, 1);
    CheckEq(WorkerJoin(lw), 0, "the lower-priority thread exits");

    /* Equal priorities share the CPU. */
    atomic_store(&g_stop, 0);
    atomic_int a_count = 0;
    atomic_int b_count = 0;
    Worker *aw = WorkerStartAt(SpinCount, &a_count, 4);
    Worker *bw = WorkerStartAt(SpinCount, &b_count, 4);
    Sleep(150);
    atomic_store(&g_stop, 1);
    Check(atomic_load(&a_count) > 0 && atomic_load(&b_count) > 0,
          "two equal-priority spinners both make progress");
    WorkerJoin(aw);
    WorkerJoin(bw);

    /* A new thread inherits its creator's priority. */
    LogReset();
    Worker *iw = WorkerStart(LogOnce, (void *)(uintptr_t)7);
    for (int i = 0; i < 50 && atomic_load(&g_log_len) == 0; i++)
        Yield();
    Check(atomic_load(&g_log_len) == 1, "a new thread inherits its creator's priority");
    WorkerJoin(iw);

    LogReset();
    Worker *pw = WorkerStart(LogOnce, (void *)(uintptr_t)8);
    for (int i = 0; i < 50000000 && atomic_load(&g_log_len) == 0; i++) {
    }
    Check(atomic_load(&g_log_len) == 1, "a peer readied while we run alone gets a slice");
    WorkerJoin(pw);

    SetTaskTimeSlice(-1, 50000);
    atomic_store(&g_first_ms, 0);
    Worker *sl = WorkerStartAt(SleepOnce, (void *)(uintptr_t)2, 3);
    Sleep(1);
    int start_ms = (int)NowMs();
    Worker *peer = WorkerStart(StampOnce, NULL);
    for (int i = 0; i < 300000000 && atomic_load(&g_first_ms) == 0; i++) {
    }
    int waited_ms = atomic_load(&g_first_ms) - start_ms;
    UserspaceDebugLog("zztest: note: the equal-priority peer first ran %d ms into our slice",
                      waited_ms);
    Check(atomic_load(&g_first_ms) != 0 && waited_ms >= 30,
          "a sleeper's wakeup does not rotate equal-priority peers before the slice ends");
    WorkerJoin(peer);
    WorkerJoin(sl);
    SetTaskTimeSlice(-1, 500000);
    Sleep(1);
    LogReset();
    Worker *equal_peer = WorkerStartAt(LogOnce, (void *)(uintptr_t)2, 4);
    Worker *preemptor = WorkerStartAt(LogOnce, (void *)(uintptr_t)3, 5);
    LogPush(1);
    const int kept_place[] = {3, 1};
    Check(LogIs(2, kept_place),
          "a task preempted by a higher priority resumes ahead of an equal peer");
    WorkerJoin(equal_peer);
    WorkerJoin(preemptor);

    LogReset();
    Worker *yield_peer = WorkerStartAt(LogOnce, (void *)(uintptr_t)2, 4);
    Yield();
    LogPush(1);
    const int yielded[] = {2, 1};
    Check(LogIs(2, yielded), "Yield still lets an equal-priority peer run first");
    WorkerJoin(yield_peer);
    SetTaskTimeSlice(-1, 10000);

    /* Raising a READY thread above the caller runs it at once. */
    LogReset();
    Worker *rw = WorkerStartAt(LogOnce, (void *)(uintptr_t)2, 2);
    LogPush(1);
    CheckEq(SetTaskPriority(rw->task, 5), ZUZU_OK, "raise a ready thread's priority");
    LogPush(3);
    const int raised[] = {1, 2, 3};
    Check(LogIs(3, raised), "a ready thread raised above the caller runs immediately");
    WorkerJoin(rw);

    /* Changing the priority of a BLOCKED thread takes effect at wakeup. */
    Handle ev2 = SysCreateEvent();
    PrioJob blocked = {.h = ev2, .id = 2};
    LogReset();
    Worker *bkw = WorkerStartAt(WaitThenLog, &blocked, 1);
    Sleep(20);
    CheckEq(SetTaskPriority(bkw->task, 6), ZUZU_OK, "raise a blocked thread's priority");
    LogPush(1);
    Signal(ev2, 1, false);
    LogPush(3);
    const int woken[] = {1, 2, 3};
    Check(LogIs(3, woken), "a blocked thread raised above the caller preempts at wakeup");
    WorkerJoin(bkw);
    SysCloseHandle(ev2);

    /* Lowering the caller's own priority yields to a ready higher thread. */
    LogReset();
    Worker *dw = WorkerStartAt(LogOnce, (void *)(uintptr_t)2, 3);
    LogPush(1);
    CheckEq(SetTaskPriority(-1, 2), ZUZU_OK, "lower the caller's own priority");
    LogPush(3);
    const int lowered[] = {1, 2, 3};
    Check(LogIs(3, lowered), "lowering own priority below a ready thread yields at once");
    SetTaskPriority(-1, 4);
    WorkerJoin(dw);

    /* Random priority changes across ready threads. */
    atomic_store(&g_stop, 0);
    atomic_int churn_count[4] = {0, 0, 0, 0};
    Worker *churn[4];
    for (int i = 0; i < 4; i++)
        churn[i] = WorkerStartAt(SpinYield, &churn_count[i], 1 + (i % 3));
    uint32_t seed = 12345;
    for (int i = 0; i < 300; i++) {
        seed = (seed * 1103515245U) + 12345U;
        int victim = (int)((seed >> 16) % 4U);
        uint32_t prio = 1 + ((seed >> 8) % 3U);
        if (churn[victim])
            SetTaskPriority(churn[victim]->task, prio);
        if ((i & 7) == 0)
            Sleep(1);
    }
    atomic_store(&g_stop, 1);
    int joined = 0;
    for (int i = 0; i < 4; i++)
        if (churn[i] && WorkerJoin(churn[i]) == 0)
            joined++;
    CheckEq(joined, 4, "300 random priority changes across 4 ready threads");

    /* A Call hands off to the server only when nothing higher is ready. */
    Handle port = SysCreatePort();
    PrioJob serve = {.h = port, .id = 3};
    LogReset();
    Worker *sw = WorkerStartAt(ServeOnceLogged, &serve, 1);
    Sleep(20);
    Worker *mw = WorkerStartAt(LogOnce, (void *)(uintptr_t)2, 3);
    uint32_t op = 1;
    memcpy(GetMessageBox(), &op, sizeof(op));
    CheckEq(Call(port, sizeof(op), -1).r0, ZUZU_OK, "Call completes");
    LogPush(4);
    const int served_first[] = {3, 4};
    Check(LogIs(2, served_first),
          "a server runs at its caller's priority, ahead of a thread in between");
    WorkerJoin(sw);
    WorkerJoin(mw);
    const int then_middle[] = {3, 4, 2};
    Check(LogIs(3, then_middle), "the thread in between runs once the call is done");
    SysCloseHandle(port);

    Handle decay_port = SysCreatePort();
    PrioJob decay_job = {.h = decay_port, .id = 5};
    LogReset();
    Worker *dsw = WorkerStartAt(ServeThenLog, &decay_job, 1);
    Sleep(20);
    uint32_t decay_op = 1;
    memcpy(GetMessageBox(), &decay_op, sizeof(decay_op));
    CheckEq(Call(decay_port, sizeof(decay_op), -1).r0, ZUZU_OK, "Call to the decay server");
    LogPush(4);
    const int caller_first[] = {4};
    Check(LogIs(1, caller_first), "a server drops back to its own priority after Reply");
    WorkerJoin(dsw);
    const int server_after[] = {4, 5};
    Check(LogIs(2, server_after), "the server finishes after the caller has resumed");
    SysCloseHandle(decay_port);

    /* Known gaps, flipped to real checks as C1 and C2 land. */
    Handle ev3 = SysCreateEvent();
    PrioJob low_wait = {.h = ev3, .id = 10};
    PrioJob high_wait = {.h = ev3, .id = 20};
    LogReset();
    Worker *lwt = WorkerStartAt(WaitThenLog, &low_wait, 1);
    Sleep(20);
    Worker *hwt = WorkerStartAt(WaitThenLog, &high_wait, 5);
    Signal(ev3, 1, false);
    Sleep(20);
    Check(atomic_load(&g_log_len) >= 1 && atomic_load(&g_log[0]) == 20,
          "an event wakes its highest-priority waiter first");
    Signal(ev3, 1, false);
    WorkerJoin(lwt);
    WorkerJoin(hwt);
    SysCloseHandle(ev3);

    Handle ev4 = SysCreateEvent();
    PrioJob first_wait = {.h = ev4, .id = 10};
    PrioJob second_wait = {.h = ev4, .id = 11};
    LogReset();
    Worker *fw = WorkerStartAt(WaitThenLog, &first_wait, 3);
    Sleep(20);
    Worker *sw2 = WorkerStartAt(WaitThenLog, &second_wait, 3);
    Sleep(20);
    Signal(ev4, 1, false);
    Sleep(20);
    Check(atomic_load(&g_log_len) >= 1 && atomic_load(&g_log[0]) == 10,
          "equal-priority waiters are woken in arrival order");
    Signal(ev4, 1, false);
    WorkerJoin(fw);
    WorkerJoin(sw2);
    SysCloseHandle(ev4);

    Handle port2 = SysCreatePort();
    PrioJob rx_low = {.h = port2, .id = 10};
    PrioJob rx_high = {.h = port2, .id = 20};
    LogReset();
    Worker *rl = WorkerStartAt(ServeOnceLogged, &rx_low, 1);
    Sleep(20);
    Worker *rh = WorkerStartAt(ServeOnceLogged, &rx_high, 5);
    memcpy(GetMessageBox(), &op, sizeof(op));
    Call(port2, sizeof(op), -1);
    Check(atomic_load(&g_log_len) >= 1 && atomic_load(&g_log[0]) == 20,
          "a Call is delivered to the highest-priority waiting server");
    Call(port2, sizeof(op), -1);
    WorkerJoin(rl);
    WorkerJoin(rh);
    SysCloseHandle(port2);

    Handle port3 = SysCreatePort();
    PrioJob tx_low = {.h = port3, .id = 10};
    PrioJob tx_high = {.h = port3, .id = 20};
    Worker *cl = WorkerStartAt(CallWithId, &tx_low, 1);
    Sleep(20);
    Worker *ch = WorkerStartAt(CallWithId, &tx_high, 5);
    PortWaitResult first = FormatToPortWait(WaitOn(port3, 2000));
    uint32_t first_id = 0;
    memcpy(&first_id, GetMessageBox(), sizeof(first_id));
    Reply(0, -1);
    PortWaitResult second = FormatToPortWait(WaitOn(port3, 2000));
    Reply(0, -1);
    Check(first.status == ZUZU_OK && second.status == ZUZU_OK, "both queued callers are served");
    Check(first_id == 20, "the highest-priority queued caller is served first");
    WorkerJoin(cl);
    WorkerJoin(ch);
    SysCloseHandle(port3);

    SetTaskPriority(-1, 6);
    Handle port4 = SysCreatePort();
    PrioJob inv_server = {.h = port4, .id = 3};
    PrioJob inv_caller = {.h = port4, .id = 1};
    atomic_store(&g_stop, 0);
    atomic_store(&g_done, 0);
    atomic_int middle_count = 0;
    Worker *is = WorkerStartAt(ServeOnceLogged, &inv_server, 1);
    Sleep(20);
    Worker *im = WorkerStartAt(SpinCount, &middle_count, 3);
    Worker *ic = WorkerStartAt(CallThenDone, &inv_caller, 4);
    Sleep(200);
    Check(atomic_load(&g_done) == 1,
          "a high-priority caller is not starved by a middle-priority spinner");
    atomic_store(&g_stop, 1);
    WorkerJoin(im);
    WorkerJoin(ic);
    WorkerJoin(is);
    SysCloseHandle(port4);

    Handle chain_p1 = SysCreatePort();
    Handle chain_p2 = SysCreatePort();
    ChainJob chain_c = {.in = chain_p2, .gate = -1, .id = 7};
    ChainJob chain_b = {.in = chain_p1, .out = chain_p2, .gate = -1};
    PrioJob chain_a = {.h = chain_p1, .id = 1};
    atomic_store(&g_stop, 0);
    atomic_store(&g_done, 0);
    atomic_int chain_spin = 0;
    Worker *chain_cw = WorkerStartAt(GatedServer, &chain_c, 1);
    Worker *chain_bw = WorkerStartAt(ChainRelay, &chain_b, 2);
    Sleep(20);
    Worker *chain_mw = WorkerStartAt(SpinCount, &chain_spin, 3);
    Worker *chain_aw = WorkerStartAt(CallThenDone, &chain_a, 5);
    Sleep(200);
    Check(atomic_load(&g_done) == 1, "inheritance carries through a chain of calls");
    atomic_store(&g_stop, 1);
    WorkerJoin(chain_mw);
    WorkerJoin(chain_aw);
    WorkerJoin(chain_bw);
    WorkerJoin(chain_cw);
    SysCloseHandle(chain_p1);
    SysCloseHandle(chain_p2);

    Handle prop_p1 = SysCreatePort();
    Handle prop_p2 = SysCreatePort();
    Handle prop_gate = SysCreateEvent();
    ChainJob prop_c = {.in = prop_p2, .gate = prop_gate, .id = 8};
    ChainJob prop_b = {.in = prop_p1, .out = prop_p2, .gate = -1};
    PrioJob prop_a = {.h = prop_p1, .id = 1};
    atomic_store(&g_stop, 0);
    atomic_store(&g_done, 0);
    LogReset();
    atomic_int prop_spin = 0;
    Worker *prop_cw = WorkerStartAt(GatedServer, &prop_c, 1);
    Worker *prop_bw = WorkerStartAt(ChainRelay, &prop_b, 2);
    Sleep(20);
    Worker *prop_aw = WorkerStartAt(CallThenDone, &prop_a, 2);
    Sleep(50);
    Worker *prop_mw = WorkerStartAt(SpinCount, &prop_spin, 3);
    CheckEq(SetTaskPriority(prop_bw->task, 5), ZUZU_OK, "raise the middle task of a call chain");
    Signal(prop_gate, 1, false);
    Sleep(100);
    const int propagated[] = {8};
    Check(LogIs(1, propagated),
          "raising a waiting caller's priority raises the server it waits on");
    atomic_store(&g_stop, 1);
    WorkerJoin(prop_mw);
    WorkerJoin(prop_aw);
    WorkerJoin(prop_bw);
    WorkerJoin(prop_cw);
    SysCloseHandle(prop_p1);
    SysCloseHandle(prop_p2);
    SysCloseHandle(prop_gate);

    Handle kill_port = SysCreatePort();
    Handle kill_gate = SysCreateEvent();
    ChainJob kill_srv = {.in = kill_port, .gate = kill_gate, .id = 9};
    PrioJob kill_caller = {.h = kill_port, .id = 1};
    atomic_store(&g_stop, 0);
    LogReset();
    atomic_int kill_spin = 0;
    Worker *kill_sw = WorkerStartAt(GatedServer, &kill_srv, 1);
    Sleep(20);
    Worker *kill_cw = WorkerStartAt(CallThenDone, &kill_caller, 5);
    Sleep(50);
    Worker *kill_mw = WorkerStartAt(SpinCount, &kill_spin, 3);
    KillTask(kill_cw->task);
    Signal(kill_gate, 1, false);
    Sleep(100);
    Check(atomic_load(&g_log_len) == 0,
          "a server falls back to its own priority when its caller dies");
    atomic_store(&g_stop, 1);
    WorkerJoin(kill_mw);
    WorkerJoin(kill_cw);
    WorkerJoin(kill_sw);
    SysCloseHandle(kill_port);
    SysCloseHandle(kill_gate);

    Handle queue_port = SysCreatePort();
    Handle queue_gate = SysCreateEvent();
    ChainJob queue_srv = {.in = queue_port, .gate = queue_gate, .id = 11};
    PrioJob queue_low = {.h = queue_port, .id = 1};
    PrioJob queue_high = {.h = queue_port, .id = 2};
    atomic_store(&g_stop, 0);
    LogReset();
    atomic_int queue_spin = 0;
    Worker *queue_sw = WorkerStartAt(GatedServer, &queue_srv, 1);
    Sleep(20);
    Worker *queue_lw = WorkerStartAt(CallWithId, &queue_low, 2);
    Sleep(50);
    Worker *queue_mw = WorkerStartAt(SpinCount, &queue_spin, 3);
    Worker *queue_hw = WorkerStartAt(CallWithId, &queue_high, 5);
    Sleep(50);
    Signal(queue_gate, 1, false);
    Sleep(100);
    const int boosted_by_queue[] = {11};
    Check(LogIs(1, boosted_by_queue),
          "a busy server is boosted by a higher-priority caller queued behind it");
    atomic_store(&g_stop, 1);
    KillTask(queue_hw->task);
    WorkerJoin(queue_mw);
    WorkerJoin(queue_lw);
    WorkerJoin(queue_hw);
    WorkerJoin(queue_sw);
    SysCloseHandle(queue_port);
    SysCloseHandle(queue_gate);

    Handle drop_port = SysCreatePort();
    Handle drop_gate = SysCreateEvent();
    ChainJob drop_srv = {.in = drop_port, .gate = drop_gate, .id = 12};
    PrioJob drop_low = {.h = drop_port, .id = 1};
    PrioJob drop_high = {.h = drop_port, .id = 2};
    atomic_store(&g_stop, 0);
    LogReset();
    atomic_int drop_spin = 0;
    Worker *drop_sw = WorkerStartAt(GatedServer, &drop_srv, 1);
    Sleep(20);
    Worker *drop_lw = WorkerStartAt(CallWithId, &drop_low, 2);
    Sleep(50);
    Worker *drop_mw = WorkerStartAt(SpinCount, &drop_spin, 3);
    Worker *drop_hw = WorkerStartAt(CallWithId, &drop_high, 5);
    Sleep(50);
    KillTask(drop_hw->task);
    Signal(drop_gate, 1, false);
    Sleep(100);
    Check(atomic_load(&g_log_len) == 0,
          "a server stops being boosted when the caller queued behind it dies");
    atomic_store(&g_stop, 1);
    WorkerJoin(drop_mw);
    WorkerJoin(drop_lw);
    WorkerJoin(drop_hw);
    WorkerJoin(drop_sw);
    SysCloseHandle(drop_port);
    SysCloseHandle(drop_gate);

    Handle mutual_a = SysCreatePort();
    Handle mutual_b = SysCreatePort();
    ChainJob mutual_p = {.in = mutual_a, .out = mutual_b, .gate = -1};
    ChainJob mutual_q = {.in = mutual_b, .out = mutual_a, .gate = -1};
    PrioJob mutual_x = {.h = mutual_a, .id = 1};
    PrioJob mutual_y = {.h = mutual_b, .id = 2};
    Worker *mutual_pw = WorkerStartAt(ChainRelay, &mutual_p, 1);
    Worker *mutual_qw = WorkerStartAt(ChainRelay, &mutual_q, 1);
    Sleep(20);
    Worker *mutual_xw = WorkerStartAt(CallWithId, &mutual_x, 4);
    Worker *mutual_yw = WorkerStartAt(CallWithId, &mutual_y, 5);
    CheckEq(Sleep(100), ZUZU_OK, "priority boosting terminates when servers wait on each other");
    KillTask(mutual_xw->task);
    KillTask(mutual_yw->task);
    KillTask(mutual_pw->task);
    KillTask(mutual_qw->task);
    WorkerJoin(mutual_xw);
    WorkerJoin(mutual_yw);
    WorkerJoin(mutual_pw);
    WorkerJoin(mutual_qw);
    SysCloseHandle(mutual_a);
    SysCloseHandle(mutual_b);

    SetTaskPriority(-1, 1);
    SetTaskTimeSlice(-1, 5000);
}

static int32_t TcbPack(void)
{
    const ThreadLocalData *tls = GetTls();
    return (int32_t)(tls->prio | (tls->max_prio << 8));
}

static int32_t TcbReadOwn(void *arg)
{
    (void)arg;
    return TcbPack();
}

static int32_t TcbSetSelf(void *arg)
{
    (void)arg;
    SetTaskPriority(-1, 2);
    return TcbPack();
}

static int32_t TcbClampSelf(void *arg)
{
    (void)arg;
    SetTaskPriority(-1, 4);
    SetTaskMaxPriority(-1, 1);
    return TcbPack();
}

static int32_t TcbGated(void *arg)
{
    volatile int *go = arg;
    while (!*go)
        Sleep(5);
    return TcbPack();
}

static void TestTcbPriority(void)
{
    BeginSection("tcb priority");

    CheckEq(TcbPack(), 1 | (7 << 8), "own TCB shows base 1, max 7");

    Worker *w = WorkerStartAt(TcbReadOwn, NULL, 3);
    Check(w != NULL, "worker at priority 3 starts");
    if (w)
        CheckEq(WorkerJoin(w), 3 | (7 << 8), "new thread's TCB shows the priority it was given");

    w = WorkerStart(TcbSetSelf, NULL);
    Check(w != NULL, "self-set worker starts");
    if (w)
        CheckEq(WorkerJoin(w), 2 | (7 << 8), "SetPriority(-1) updates the TCB");

    w = WorkerStart(TcbClampSelf, NULL);
    Check(w != NULL, "self-clamp worker starts");
    if (w)
        CheckEq(WorkerJoin(w), 1 | (1 << 8), "lowering own max clamps base and updates the TCB");

    static volatile int go;
    go = 0;
    w = WorkerStart(TcbGated, (void *)&go);
    Check(w != NULL, "gated worker starts");
    if (w) {
        CheckEq(SetTaskPriority(w->task, 4), ZUZU_OK, "SetPriority on a thread handle");
        CheckEq(SetTaskMaxPriority(w->task, 2), ZUZU_OK, "SetMaxPriority on a thread handle");
        CheckEq(SetTaskPriority(w->task, 5), ERR_NOPERM,
                "priority above the target's max is refused");
        go = 1;
        CheckEq(WorkerJoin(w), 2 | (2 << 8), "handle path updates the target's TCB and clamps base");
    }
}

/* ---------------- suspend and inspect ---------------- */

static void TestSuspend(void)
{
    BeginSection("suspend and inspect");

    Kitten k;
    TaskRegs a, b;
    SpaceWaitResult sw;

    KittenCreate(&k, kCodeCount, sizeof(kCodeCount));
    KittenStart(&k, 0, 0);
    Sleep(20);
    CheckEq(SuspendTask(k.task), ZUZU_OK, "suspend a spinning kitten");
    CheckEq(SuspendTask(k.task), ZUZU_OK, "suspending twice is a no-op");
    CheckEq(GetTaskRegs(k.task, &a), ZUZU_OK, "GetRegs on a suspended task OK");
    Sleep(30);
    GetTaskRegs(k.task, &b);
    CheckEq(b.gp[4], a.gp[4], "a suspended task does not run");
    Check((uint32_t)a.pc >= USER_ELF_BASE && (uint32_t)a.pc < USER_ELF_BASE + sizeof(kCodeCount),
          "pc is inside its code");
    CheckEq((uint32_t)a.sp, (uint32_t)USR_SP, "sp is its untouched stack top");
    CheckEq((uint32_t)a.flags & 0x1Fu, USER_MODE, "it is stopped in user mode");
    CheckEq(ResumeTask(k.task), ZUZU_OK, "resume it");
    CheckEq(ResumeTask(k.task), ERR_BADARG, "resume a running task -> BADARG");
    Sleep(30);
    SuspendTask(k.task);
    GetTaskRegs(k.task, &b);
    Check(b.gp[4] != a.gp[4], "after resume it runs again");

    b.flags = (Register)PRIV_FLAGS;
    CheckEq(SetTaskRegs(k.task, &b), ZUZU_OK, "SetRegs with privileged flags is accepted");
    GetTaskRegs(k.task, &a);
    CheckEq((uint32_t)a.flags & 0x1Fu, USER_MODE, "the mode is forced back to user");
    CheckEq((uint32_t)a.flags & 0xC0u, 0u, "IRQ/FIQ masks are never taken from the caller");
    CheckEq((uint32_t)a.flags & 0xF0000000u, 0xF0000000u, "condition flags are kept");
    a.pc += 2;
    CheckEq(SetTaskRegs(k.task, &a), ERR_BADARG, "misaligned ARM pc -> BADARG");

    CheckEq(KillTask(k.task), ZUZU_OK, "kill a suspended task");
    sw = FormatToSpaceWait(WaitOn(k.space, 2000));
    CheckEq(sw.exit_status, ERR_DEAD, "a killed suspended task dies");
    CheckEq(SuspendTask(k.task), ERR_DEAD, "suspend a dead task -> DEAD");
    KittenFree(&k);

    KittenCreate(&k, kCodeLoopThenQuit9, sizeof(kCodeLoopThenQuit9));
    KittenStart(&k, 0, 0);
    Sleep(10);
    SuspendTask(k.task);
    GetTaskRegs(k.task, &a);
    CheckEq((uint32_t)a.pc, (uint32_t)USER_ELF_BASE, "it sits on its loop");
    a.pc = (Register)(USER_ELF_BASE + 4u);
    CheckEq(SetTaskRegs(k.task, &a), ZUZU_OK, "move pc past the loop");
    ResumeTask(k.task);
    sw = FormatToSpaceWait(WaitOn(k.space, 2000));
    CheckEq(sw.exit_status, 9, "SetRegs redirected execution");
    KittenFree(&k);

    Handle ev = SysCreateEvent();
    KittenCreate(&k, kCodeWaitQuitBits, sizeof(kCodeWaitQuitBits));
    SvcResult g = SysGrantHandle(ev, k.space, PERM_WAIT);
    KittenStart(&k, (uint32_t)g.r1, 0);
    Sleep(20);
    CheckEq(SuspendTask(k.task), ZUZU_OK, "suspend a task blocked in WaitOn");
    CheckEq(GetTaskRegs(k.task, &a), ZUZU_OK, "GetRegs on a blocked suspended task OK");
    CheckEq(SetTaskRegs(k.task, &a), ERR_BUSY, "SetRegs while it is mid-syscall -> BUSY");
    Signal(ev, 5, false);
    CheckEq(WaitOn(k.space, 100).r0, ERR_TIMEOUT, "woken while suspended, it stays parked");
    CheckEq(ResumeTask(k.task), ZUZU_OK, "resume it");
    sw = FormatToSpaceWait(WaitOn(k.space, 2000));
    CheckEq(sw.exit_status, 5, "it returns the bits signalled while it was suspended");
    KittenFree(&k);
    SysCloseHandle(ev);
}

/* r0 = a port handle; Call(r0, xlen 0, no grant); quit with the reply status */
#ifdef __aarch64__
static const uint32_t kCodeCallQuit[] = {0xD2800001, 0x92800002, 0x92800003, SYS(SVC_CALL), SYS(SVC_QUIT)};
#else
static const uint32_t kCodeCallQuit[] = {0xE3A01000, 0xE3E02000, 0xE3E03000, SYS(SVC_CALL),
                                         SYS(SVC_QUIT)}; /* r3 = -1: no timeout */
#endif

/* ---------------- waiter re-sort (#25) ---------------- */

static void TestWaiterResort(void)
{
    BeginSection("waiter re-sort");
    SetTaskPriority(-1, 6);

    Handle ev = SysCreateEvent();
    Kitten w[3];
    for (int i = 0; i < 3; i++) {
        KittenCreate(&w[i], kCodeWaitQuitBits, sizeof(kCodeWaitQuitBits));
        SetTaskPriority(w[i].task, (uint32_t)i + 1);
        SvcResult g = SysGrantHandle(ev, w[i].space, PERM_WAIT);
        KittenStart(&w[i], (uint32_t)g.r1, 0);
    }
    Sleep(30);
    CheckEq(SetTaskPriority(w[0].task, 5), ZUZU_OK, "raise the lowest event waiter above the rest");
    Signal(ev, 1, false);
    SpaceWaitResult sw = FormatToSpaceWait(WaitOn(w[0].space, 500));
    CheckEq(sw.status, ZUZU_OK, "the raised waiter is woken first");
    CheckEq(sw.exit_status, 1, "and receives the signalled bits");
    CheckEq(WaitOn(w[1].space, 0).r0, ERR_TIMEOUT, "the other waiters keep waiting");
    CheckEq(WaitOn(w[2].space, 0).r0, ERR_TIMEOUT, "the other waiters keep waiting");
    for (int i = 0; i < 3; i++)
        KittenFree(&w[i]);
    SysCloseHandle(ev);

    Handle port = SysCreatePort();
    Kitten c[3];
    for (int i = 0; i < 3; i++) {
        KittenCreate(&c[i], kCodeCallQuit, sizeof(kCodeCallQuit));
        SetTaskPriority(c[i].task, (uint32_t)i + 1);
        Handle dup = -1, in_kitten = -1;
        DuplicateHandle(port, PERM_SEND | PERM_TXFR, (Marker)(i + 1), &dup);
        GrantHandle(dup, c[i].space, PERM_SEND, &in_kitten);
        SysCloseHandle(dup);
        KittenStart(&c[i], (uint32_t)in_kitten, 0);
    }
    Sleep(30);
    CheckEq(SetTaskPriority(c[0].task, 5), ZUZU_OK,
            "raise the lowest queued caller above the rest");
    PortWaitResult r = WaitOnPort(port, 500);
    CheckEq(r.status, ZUZU_OK, "receive the first queued call");
    CheckEq((int32_t)r.sender, 1, "the raised caller is received first");
    Reply(0, -1);
    for (int n = 0; n < 2; n++) {
        r = WaitOnPort(port, 500);
        if (r.status == ZUZU_OK)
            Reply(0, -1);
    }
    for (int i = 0; i < 3; i++) {
        sw = FormatToSpaceWait(WaitOn(c[i].space, 1000));
        CheckEq(sw.exit_status, ZUZU_OK, "every caller gets its reply");
        KittenFree(&c[i]);
    }
    SysCloseHandle(port);
    SetTaskPriority(-1, 4);
}

/* r0 = a ticket; ReplyTo(r0, xlen 0, no grant): r2 = RECV_TICKET (-2); quit with the result */
#ifdef __aarch64__
static const uint32_t kCodeReplyTicket[] = {0xAA0003E3, 0xD2800000, 0x92800001, 0x92800022, SYS(SVC_REPLY), SYS(SVC_QUIT)};
#else
static const uint32_t kCodeReplyTicket[] = {0xE1A03000, 0xE3A00000, 0xE3E01000,
                                            0xE3E02001, SYS(SVC_REPLY), SYS(SVC_QUIT)};
#endif

/* ---------------- hold (#26) ---------------- */

typedef struct {
    Handle port;
    uint32_t tag;
    Err status;
    uint32_t reply_len;
    uint32_t reply_word;
    Handle granted;
} HoldCaller;

typedef struct {
    Handle port;
    Ticket ticket;
    uint32_t word;
    Err rc;
} HoldHelper;

static int32_t HoldCallerFn(void *arg)
{
    HoldCaller *c = arg;
    memcpy(GetMessageBox(), &c->tag, sizeof(c->tag));
    SvcResult r = Call(c->port, sizeof(c->tag), -1);
    c->status = (Err)r.r0;
    c->reply_len = (uint32_t)r.r1;
    c->granted = (Handle)r.r3;
    if (r.r0 == ZUZU_OK && (uint32_t)r.r1 >= sizeof(c->reply_word))
        memcpy(&c->reply_word, GetMessageBox(), sizeof(c->reply_word));
    return 0;
}

static int32_t HoldAnswerFn(void *arg)
{
    HoldHelper *h = arg;
    memcpy(GetMessageBox(), &h->word, sizeof(h->word));
    h->rc = ReplyTo(h->ticket, sizeof(h->word), -1);
    return 0;
}

static int32_t HoldParkFn(void *arg)
{
    HoldHelper *h = arg;
    PortWaitResult r = WaitOnPort(h->port, 1000);
    if (r.status != ZUZU_OK)
        return r.status;
    h->rc = Hold(&h->ticket);
    return 0;
}

static uint32_t HeldTag(void)
{
    uint32_t tag = 0;
    memcpy(&tag, GetMessageBox(), sizeof(tag));
    return tag;
}

static void HoldSetReply(uint32_t word) { memcpy(GetMessageBox(), &word, sizeof(word)); }

static Handle GrantPortInto(Handle port, Handle space)
{
    Handle dup = -1, in_space = -1;
    DuplicateHandle(port, PERM_SEND | PERM_TXFR, MARKER_NONE, &dup);
    GrantHandle(dup, space, PERM_SEND, &in_space);
    SysCloseHandle(dup);
    return in_space;
}

static void TestHold(void)
{
    BeginSection("hold");

    Handle port = SysCreatePort();
    Ticket ta = 0, tb = 0, tc = 0;
    PortWaitResult r;

    CheckEq(Hold(&ta), ERR_BADARG, "Hold with no call in hand -> BADARG");

    HoldCaller a = {.port = port, .tag = 0xA};
    Worker *wa = WorkerStart(HoldCallerFn, &a);
    r = WaitOnPort(port, 1000);
    CheckEq(r.status, ZUZU_OK, "receive A");
    CheckEq(HeldTag(), 0xA, "it is A's request");
    CheckEq(Hold(&ta), ZUZU_OK, "park A");
    Check(ta != 0, "the ticket is non-zero");
    CheckEq(Hold(&tb), ERR_BADARG, "Hold twice -> BADARG");

    HoldCaller b = {.port = port, .tag = 0xB};
    Worker *wb = WorkerStart(HoldCallerFn, &b);
    r = WaitOnPort(port, 1000);
    CheckEq(HeldTag(), 0xB, "the server receives B while A is parked");
    HoldSetReply(0xB0);
    CheckEq(Reply(4, -1), ZUZU_OK, "reply to B");
    WorkerJoin(wb);
    CheckEq(b.reply_word, 0xB0, "B gets its reply");
    CheckEq(WaitOn(wa->task, 30).r0, ERR_TIMEOUT, "A is still parked");

    HoldSetReply(0xA0);
    CheckEq(ReplyTo(ta, 4, -1), ZUZU_OK, "answer A by its ticket");
    WorkerJoin(wa);
    CheckEq(a.status, ZUZU_OK, "A's call completes");
    CheckEq(a.reply_len, 4, "with the answer's length");
    CheckEq(a.reply_word, 0xA0, "and its payload");
    CheckEq(ReplyTo(ta, 0, -1), ERR_NOENT, "a ticket answers only once");

    HoldCaller c = {.port = port, .tag = 0xC};
    Worker *wc = WorkerStart(HoldCallerFn, &c);
    WaitOnPort(port, 1000);
    Hold(&tc);
    CheckEq(ReplyTo(tc ^ (1u << 16), 0, -1), ERR_NOENT, "a forged generation -> NOENT");
    HoldHelper ans = {.ticket = tc, .word = 0xC0};
    WorkerJoin(WorkerStart(HoldAnswerFn, &ans));
    CheckEq(ans.rc, ZUZU_OK, "another thread of the server answers");
    WorkerJoin(wc);
    CheckEq(c.reply_word, 0xC0, "the caller gets that thread's payload");

    HoldCaller d = {.port = port, .tag = 0xD};
    Worker *wd = WorkerStart(HoldCallerFn, &d);
    WaitOnPort(port, 1000);
    Hold(&tb);
    Handle gev = SysCreateEvent();
    Handle gdup = -1;
    DuplicateHandle(gev, PERM_SEND | PERM_TXFR, MARKER_NONE, &gdup);
    CheckEq(ReplyTo(tb, 0, gdup), ZUZU_OK, "answer a parked call with a granted handle");
    WorkerJoin(wd);
    Check(d.granted >= 0, "the parked caller receives the grant");
    CheckEq(QueryHandle(d.granted, QUERY_TYPE).r1, ZH_EVENT, "and it is the granted event");
    SysCloseHandle(d.granted);
    SysCloseHandle(gdup);
    SysCloseHandle(gev);

    HoldHelper park = {.port = port};
    Worker *wp = WorkerStart(HoldParkFn, &park);
    Sleep(10);
    HoldCaller e = {.port = port, .tag = 0xE};
    Worker *we = WorkerStart(HoldCallerFn, &e);
    CheckEq(WorkerJoin(wp), 0, "a server thread parks a call and exits");
    CheckEq(park.rc, ZUZU_OK, "its Hold succeeded");
    HoldSetReply(0xE0);
    CheckEq(ReplyTo(park.ticket, 4, -1), ZUZU_OK, "the call outlives the thread that parked it");
    WorkerJoin(we);
    CheckEq(e.reply_word, 0xE0, "and its caller gets the answer");

    Handle alias = -1;
    DuplicateHandle(port, PERM_WAIT, MARKER_NONE, &alias);
    HoldCaller f = {.port = port, .tag = 0xF};
    Worker *wf = WorkerStart(HoldCallerFn, &f);
    WaitOnPort(alias, 1000);
    CheckEq(Hold(&tb), ZUZU_OK, "park a call received through a second handle");
    SysCloseHandle(alias);
    CheckEq(ReplyTo(tb, 0, -1), ERR_BADHANDLE, "closing that handle invalidates its tickets");

    Kitten k;
    KittenCreate(&k, kCodeReplyTicket, sizeof(kCodeReplyTicket));
    KittenStart(&k, tb, 0);
    SpaceWaitResult sw = FormatToSpaceWait(WaitOn(k.space, 2000));
    CheckEq(sw.exit_status, ERR_BADHANDLE, "a ticket means nothing in another Space");
    KittenFree(&k);

    CheckEq(DestroyHandle(port), ZUZU_OK, "destroy the port with a call still parked");
    WorkerJoin(wf);
    CheckEq(f.status, ERR_DEAD, "the parked caller fails with DEAD");

    Handle p2 = SysCreatePort();
    KittenCreate(&k, kCodeCallQuit, sizeof(kCodeCallQuit));
    KittenStart(&k, (uint32_t)GrantPortInto(p2, k.space), 0);
    WaitOnPort(p2, 1000);
    CheckEq(Hold(&tb), ZUZU_OK, "park a call from another Space");
    KittenFree(&k);
    CheckEq(ReplyTo(tb, 0, -1), ERR_NOENT, "a caller that died while parked -> NOENT");

    KittenCreate(&k, kCodeCallQuit, sizeof(kCodeCallQuit));
    Handle in_k = GrantPortInto(p2, k.space);
    Handle extra[PORT_HELD_SLOTS_TEST];
    KittenStart(&k, (Register)in_k, 0);
    for (int i = 0; i < PORT_HELD_SLOTS_TEST; i++) {
        extra[i] = CreateTask(k.space);
        StartTask(extra[i], (void *)USER_ELF_BASE, (void *)USR_SP, (Register)in_k, 0);
    }
    int parked = 0;
    for (int i = 0; i < PORT_HELD_SLOTS_TEST; i++) {
        if (WaitOnPort(p2, 1000).status != ZUZU_OK || Hold(&tb) != ZUZU_OK)
            break;
        parked++;
    }
    CheckEq(parked, PORT_HELD_SLOTS_TEST, "a port parks 64 calls");
    CheckEq(WaitOnPort(p2, 1000).status, ZUZU_OK, "a 65th call arrives");
    CheckEq(Hold(&tb), ERR_NOMEM, "parking it -> NOMEM");
    CheckEq(Reply(0, -1), ZUZU_OK, "it can still be answered directly");
    for (int i = 0; i < PORT_HELD_SLOTS_TEST; i++)
        SysCloseHandle(extra[i]);
    KittenFree(&k);

    KittenCreate(&k, kCodeCallQuit, sizeof(kCodeCallQuit));
    KittenStart(&k, (uint32_t)GrantPortInto(p2, k.space), 0);
    WaitOnPort(p2, 1000);
    CheckEq(Hold(&tb), ZUZU_OK, "callers dying frees all 64 slots for reuse");
    CheckEq(ReplyTo(tb, 0, -1), ZUZU_OK, "and the new parked call is answered");
    sw = FormatToSpaceWait(WaitOn(k.space, 1000));
    CheckEq(sw.exit_status, ZUZU_OK, "its caller completes");
    KittenFree(&k);
    SysCloseHandle(p2);
}

/* ---------------- owner destroy (#47) ---------------- */

/* r1 = INFINITE; WaitOn(r0); quit with the status it returned */
#ifdef __aarch64__
static const uint32_t kCodeWaitQuitStatus[] = {0x92800001, SYS(SVC_WAITON), SYS(SVC_QUIT)};
#else
static const uint32_t kCodeWaitQuitStatus[] = {0xE3E01000, SYS(SVC_WAITON), SYS(SVC_QUIT)};
#endif

static void TestOwnerDestroy(void)
{
    BeginSection("owner destroy");
    Kitten k;
    SpaceWaitResult sw;

    /* The owner destroying an Event wakes a waiter in another Space with DEAD. */
    Handle ev = SysCreateEvent();
    KittenCreate(&k, kCodeWaitQuitStatus, sizeof(kCodeWaitQuitStatus));
    SvcResult g = SysGrantHandle(ev, k.space, PERM_WAIT);
    Check(g.r0 == ZUZU_OK, "grant an event to a kitten");
    KittenStart(&k, (uint32_t)g.r1, 0);
    Sleep(20);
    CheckEq(WaitOn(k.space, TIMEOUT_POLL).r0, ERR_TIMEOUT, "the kitten blocks on the event");
    CheckEq(DestroyHandle(ev), ZUZU_OK, "the owner destroys the event");
    sw = FormatToSpaceWait(WaitOn(k.space, 2000));
    CheckEq(sw.exit_status, ERR_DEAD, "the kitten's wait ends with DEAD");
    KittenFree(&k);

    /* Closing (not destroying) the owner's handle leaves the granted one working. */
    ev = SysCreateEvent();
    KittenCreate(&k, kCodeWaitQuitStatus, sizeof(kCodeWaitQuitStatus));
    g = SysGrantHandle(ev, k.space, PERM_WAIT);
    KittenStart(&k, (uint32_t)g.r1, 0);
    Sleep(20);
    CheckEq(SysCloseHandle(ev), ZUZU_OK, "the owner closes its handle");
    CheckEq(WaitOn(k.space, 100).r0, ERR_TIMEOUT, "a close does not kill the event for others");
    KittenFree(&k);

    /* The owner destroying a Port fails a queued caller in another Space with DEAD. */
    Handle port = SysCreatePort();
    KittenCreate(&k, kCodeCallQuit, sizeof(kCodeCallQuit));
    Handle in_k = GrantPortInto(port, k.space);
    Check(in_k >= 0, "grant a port to a kitten");
    KittenStart(&k, (Register)in_k, 0);
    Sleep(20);
    CheckEq(WaitOn(k.space, TIMEOUT_POLL).r0, ERR_TIMEOUT, "the kitten's call is queued");
    CheckEq(DestroyHandle(port), ZUZU_OK, "the owner destroys the port");
    sw = FormatToSpaceWait(WaitOn(k.space, 2000));
    CheckEq(sw.exit_status, ERR_DEAD, "the queued call fails with DEAD");
    KittenFree(&k);

    /* A Call made after the owner destroyed the Port fails at once. */
    port = SysCreatePort();
    KittenCreate(&k, kCodeCallQuit, sizeof(kCodeCallQuit));
    in_k = GrantPortInto(port, k.space);
    DestroyHandle(port);
    KittenStart(&k, (Register)in_k, 0);
    sw = FormatToSpaceWait(WaitOn(k.space, 2000));
    CheckEq(sw.exit_status, ERR_DEAD, "a call on a destroyed port -> DEAD");
    KittenFree(&k);

    /* A holder that is not the owner only drops its own handle. */
    ev = SysCreateEvent();
    KittenCreate(&k, kCodeDestroyHandle, sizeof(kCodeDestroyHandle));
    g = SysGrantHandle(ev, k.space, PERM_ALL);
    KittenStart(&k, (uint32_t)g.r1, 0);
    sw = FormatToSpaceWait(WaitOn(k.space, 2000));
    CheckEq(sw.exit_status, ZUZU_OK, "a non-owner's Destroy succeeds");
    CheckEq(Signal(ev, 1, false), ZUZU_OK, "the event still works for its owner");
    CheckEq(WaitOnEvent(ev, TIMEOUT_POLL, 0, false).status, ZUZU_OK, "and its bit is delivered");
    KittenFree(&k);
    SysCloseHandle(ev);
}

/* ---------------- 8. hostile arguments ---------------- */

static void TestSecurity(void)
{
    BeginSection("hostile arguments");

    Kitten k;
    KittenCreate(&k, kCodeLoop, sizeof(kCodeLoop));
    CheckEq(ArchInvokeSvc(SVC_MANAGETASK, k.task, MNGTASK_START, (Register)0xC0000000u, 0),
            ERR_BADPTR, "Start with a kernel args pointer -> BADPTR");
    CheckEq(ArchInvokeSvc(SVC_MANAGETASK, k.task, MNGTASK_START, 0, 0), ERR_BADPTR,
            "Start with a NULL args pointer -> BADPTR");
    KittenStart(&k, 0, 0);
    SuspendTask(k.task);
    CheckEq(GetTaskRegs(k.task, (TaskRegs *)0xC0000000u), ERR_BADPTR,
            "GetRegs into kernel memory -> BADPTR");
    CheckEq(GetTaskRegs(k.task, NULL), ERR_BADPTR, "GetRegs into NULL -> BADPTR");
    CheckEq(SetTaskRegs(k.task, (const TaskRegs *)0xC0000000u), ERR_BADPTR,
            "SetRegs from kernel memory -> BADPTR");
    KittenFree(&k);

    CheckEq(QueryHandle(0x7FFFFFFF, QUERY_TYPE).r0, ERR_BADHANDLE, "Query(INT_MAX) -> BADHANDLE");
    CheckEq(QueryHandle((Handle)0x80000000u, QUERY_TYPE).r0, ERR_BADHANDLE,
            "Query(INT_MIN) -> BADHANDLE");
    CheckEq(SysCloseHandle((Handle)0xFFFFFC00u), ERR_BADHANDLE,
            "Close(garbage generation) -> BADHANDLE");

    Handle mem = CreateMem(1, 0);
    CheckEq(PtrErr(MapMem(mem, 0xC0000000u, PROT_RW)), ERR_BADARG,
            "MapMem(mem) with a kernel-space hint -> BADARG");
    SysCloseHandle(mem);
    CheckEq(UnmapMem((void *)0xC0000000u), ERR_NOENT, "Unmap(kernel address) -> NOENT");
    CheckEq(UnmapMem(0), ERR_NOENT, "Unmap(NULL) -> NOENT");
    CheckEq(Call(-100, 0, -1).r0, ERR_BADHANDLE, "Call(negative handle) -> BADHANDLE");
    CheckEq(Reply(MSG_BUF_SIZE + 1, -1), ERR_OVERFLOW,
            "Reply(oversize) is rejected before anything else");
}

/* ---------------- 9. sync library (zone / semaphore / condvar) ---------------- */

static Zone g_zone;
static int g_counter;

static int32_t ZoneWorker(void *p)
{
    (void)p;
    for (int i = 0; i < 150; i++) {
        EnterZone(&g_zone);
        int v = g_counter;
        if (i % 5 == 0)
            Yield(); /* provoke a lost update if exclusion is broken */
        g_counter = v + 1;
        ExitZone(&g_zone);
    }
    return 0;
}

static Zone g_static_zone = ZONE_INITIALIZER;

static int32_t StaticZoneWorker(void *p)
{
    (void)p;
    for (int i = 0; i < 150; i++) {
        EnterZone(&g_static_zone);
        int v = g_counter;
        if (i % 5 == 0)
            Yield();
        g_counter = v + 1;
        ExitZone(&g_static_zone);
    }
    return 0;
}

#define HEAP_WORKERS 4
#define HEAP_SLOTS 16
#define HEAP_RUN_MS 1500
#define HEAP_WARM_BYTES (256u * 1024)

/** @brief Whether all @p len bytes of @p p are @p fill. */
static bool AllBytes(const uint8_t *p, uint8_t fill, size_t len)
{
    for (size_t i = 0; i < len; i++)
        if (p[i] != fill)
            return false;
    return true;
}

/** @brief Allocates, resizes and frees blocks; returns how many were not intact. */
static int32_t HeapWorker(void *arg)
{
    uint32_t seed = 0x9E3779B9u * ((uint32_t)(uintptr_t)arg + 1);
    uint8_t *block[HEAP_SLOTS] = {0};
    size_t len[HEAP_SLOTS] = {0};
    uint8_t fill[HEAP_SLOTS] = {0};
    int32_t bad = 0;
    uint64_t end = NowMs() + HEAP_RUN_MS;
    while (NowMs() < end && bad == 0) {
        seed = (seed * 1664525u) + 1013904223u;
        uint32_t i = (seed >> 24) % HEAP_SLOTS;
        size_t want = 1 + ((seed >> 8) % 600);
        if (block[i] && !AllBytes(block[i], fill[i], len[i]))
            bad++;
        if (block[i] && (seed & 0x10000u)) {
            free(block[i]);
            block[i] = NULL;
            continue;
        }
        size_t kept = !block[i] ? 0 : len[i] < want ? len[i] : want;
        uint8_t *p = realloc(block[i], want);
        if (!p) {
            bad++;
            break;
        }
        if (!AllBytes(p, fill[i], kept))
            bad++;
        block[i] = p;
        len[i] = want;
        fill[i] = (uint8_t)(seed >> 16);
        memset(p, fill[i], want);
    }
    for (int i = 0; i < HEAP_SLOTS; i++)
        free(block[i]);
    return bad;
}

static void TestHeap(void)
{
    BeginSection("heap");

    uint8_t *p = malloc(100);
    Check(p != NULL, "malloc(100)");
    if (p) {
        memset(p, 0x5A, 100);
        Check(realloc(p, 64u * 1024 * 1024) == NULL, "realloc past the heap's limit -> NULL");
        Check(AllBytes(p, 0x5A, 100), "and the old block is intact");
        free(p);
    }
    volatile size_t huge = SIZE_MAX - 4;
    Check(malloc(huge) == NULL, "malloc(nearly SIZE_MAX) -> NULL");

    p = malloc(HEAP_WARM_BYTES);
    Check(p != NULL, "malloc(HEAP_WARM_BYTES)");
    if (p)
        memset(p, 0, HEAP_WARM_BYTES);
    free(p);

    Worker *w[HEAP_WORKERS];
    for (int i = 0; i < HEAP_WORKERS; i++)
        w[i] = WorkerStart(HeapWorker, (void *)(uintptr_t)i);
    int clean = 0;
    for (int i = 0; i < HEAP_WORKERS; i++)
        clean += (w[i] && WorkerJoin(w[i]) == 0);
    CheckEq(clean, HEAP_WORKERS, "threads sharing the heap keep their blocks intact");
}

static Semaphore g_sem;

static int32_t SemPoster(void *p)
{
    (void)p;
    for (int i = 0; i < 5; i++) {
        Sleep(10);
        PostSem(&g_sem);
    }
    return 0;
}

static CondVariable g_cv;
static Zone g_cv_zone;
static int g_cv_ready;

static int32_t CvWaiter(void *p)
{
    (void)p;
    EnterZone(&g_cv_zone);
    while (!g_cv_ready)
        WaitCondVar(&g_cv, &g_cv_zone);
    ExitZone(&g_cv_zone);
    return 1;
}

static void TestSync(void)
{
    BeginSection("sync library");

    CheckEq(InitZone(&g_zone), ZUZU_OK, "InitZone");
    CheckEq(TryEnterZone(&g_zone), ZUZU_OK, "TryEnterZone on a free zone");
    CheckEq(TryEnterZone(&g_zone), ERR_BUSY, "TryEnterZone on a held zone -> BUSY");
    ExitZone(&g_zone);
    CheckEq(TryEnterZone(&g_zone), ZUZU_OK, "ExitZone releases the zone");
    ExitZone(&g_zone);
    g_counter = 0;
    Worker *w[3];
    for (int i = 0; i < 3; i++)
        w[i] = WorkerStart(ZoneWorker, NULL);
    int clean = 0;
    for (int i = 0; i < 3; i++)
        clean += (w[i] && WorkerJoin(w[i]) == 0);
    CheckEq(clean, 3, "three contending threads finish");
    CheckEq(g_counter, 450, "no lost updates under Zone contention");
    CheckEq(DestroyZone(&g_zone), ZUZU_OK, "DestroyZone");

    CheckEq(EnterZone(&g_static_zone), ZUZU_OK, "EnterZone on a ZONE_INIT zone");
    ExitZone(&g_static_zone);
    CheckEq(g_static_zone.event, HANDLE_NONE, "an uncontended ZONE_INIT zone has no event");
    g_counter = 0;
    for (int i = 0; i < 3; i++)
        w[i] = WorkerStart(StaticZoneWorker, NULL);
    clean = 0;
    for (int i = 0; i < 3; i++)
        clean += (w[i] && WorkerJoin(w[i]) == 0);
    CheckEq(clean, 3, "three threads contending on a ZONE_INIT zone finish");
    CheckEq(g_counter, 450, "no lost updates under ZONE_INIT contention");
    Check(g_static_zone.event >= 0, "contention created the event");
    CheckEq(DestroyZone(&g_static_zone), ZUZU_OK, "DestroyZone (ZONE_INIT)");

    CheckEq(InitSem(&g_sem, 2), ZUZU_OK, "InitSem(2)");
    CheckEq(WaitSem(&g_sem), ZUZU_OK, "WaitSem consumes an initial unit");
    CheckEq(WaitSem(&g_sem), ZUZU_OK, "WaitSem consumes the second unit");
    Worker *p = WorkerStart(SemPoster, NULL);
    int got = 0;
    for (int i = 0; i < 5; i++)
        got += WaitSem(&g_sem) == ZUZU_OK;
    CheckEq(got, 5, "WaitSem blocks until each PostSem");
    CheckEq(WorkerJoin(p), 0, "poster exits");
    CheckEq(DestroySem(&g_sem), ZUZU_OK, "DestroySem");

    CheckEq(InitZone(&g_cv_zone), ZUZU_OK, "InitZone (condvar)");
    CheckEq(InitCondVar(&g_cv), ZUZU_OK, "InitCondVar");
    g_cv_ready = 0;
    Worker *cw = WorkerStart(CvWaiter, NULL);
    Sleep(40);
    EnterZone(&g_cv_zone);
    g_cv_ready = 1;
    SignalCondVar(&g_cv);
    ExitZone(&g_cv_zone);
    CheckEq(WorkerJoin(cw), 1, "WaitCondVar is woken by SignalCondVar");
    DestroyCondVar(&g_cv);
    DestroyZone(&g_cv_zone);
}

/* ---------------- 10. kitten isolation and protection ---------------- */

typedef struct {
    const char *name;
    const uint32_t *code;
    size_t bytes;
    bool with_data;
    TaskWaitOutcome outcome;
    int32_t value; /* exit status, or fault reason */
} KittenCase;

static void TestKittens(void)
{
    BeginSection("kitten isolation");

    const KittenCase cases[] = {
        {"kitten reads the syspage (mapped in every Space)", kCodeReadSyspage,
         sizeof(kCodeReadSyspage), false, TASK_EXITED, 0x50050CA7},
        {"kitten cannot read the rootsvc-only BootInfo page", kCodeReadBootInfo,
         sizeof(kCodeReadBootInfo), false, TASK_FAULTED, KILLED_FAULT_DATA},
        {"kitten cannot read kernel memory", kCodeReadKernel, sizeof(kCodeReadKernel), false,
         TASK_FAULTED, KILLED_FAULT_DATA},
        {"kitten cannot write its own read-exec code page", kCodeWriteCode, sizeof(kCodeWriteCode),
         false, TASK_FAULTED, KILLED_FAULT_DATA},
        {"kitten cannot execute a read-write data page", kCodeExecData, sizeof(kCodeExecData), true,
         TASK_FAULTED, KILLED_FAULT_PREFETCH},
        {"kitten's stack faults in on demand", kCodeStack, sizeof(kCodeStack), false, TASK_EXITED,
         9},
        {"kitten can Yield 100 times", kCodeYieldLoop, sizeof(kCodeYieldLoop), false, TASK_EXITED,
         5},
        {"kitten can Sleep", kCodeSleepQuit, sizeof(kCodeSleepQuit), false, TASK_EXITED, 6},
    };

    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        Kitten k;
        Err rc = KittenCreateEx(&k, cases[i].code, cases[i].bytes, cases[i].with_data);
        if (rc != ZUZU_OK) {
            CheckEq(rc, ZUZU_OK, cases[i].name);
            continue;
        }
        uint64_t t0 = NowMs();
        KittenStart(&k, 0, 0);
        TaskWaitResult tw = FormatToTaskWait(WaitOn(k.task, 3000));
        uint64_t dt = NowMs() - t0;
        bool ok =
            tw.status == ZUZU_OK && tw.outcome == cases[i].outcome && tw.value == cases[i].value;
        if (!ok)
            UserspaceDebugLog(
                "zztest: %s: status=%d outcome=%d value=%d (want outcome=%d value=%d)",
                cases[i].name, tw.status, tw.outcome, tw.value, cases[i].outcome, cases[i].value);
        Check(ok, cases[i].name);
        if (cases[i].code == kCodeSleepQuit)
            Check(dt + TickMs() >= 20, "kitten's Sleep(20) lasted at least 20ms");
        if (tw.outcome == TASK_FAULTED)
            KillTask(k.task);
        KittenFree(&k);
    }

    /* Many Spaces at once. */
    Kitten many[8];
    int started = 0;
    for (int i = 0; i < 8; i++) {
        if (KittenCreate(&many[i], kCodeQuit42, sizeof(kCodeQuit42)) == ZUZU_OK &&
            KittenStart(&many[i], 0, 0) == ZUZU_OK)
            started++;
    }
    CheckEq(started, 8, "eight kittens run side by side");
    int exited = 0;
    for (int i = 0; i < 8; i++) {
        SpaceWaitResult sw = FormatToSpaceWait(WaitOn(many[i].space, 3000));
        exited += sw.status == ZUZU_OK && sw.exit_status == 42;
        KittenFree(&many[i]);
    }
    CheckEq(exited, 8, "all eight exit with their own status");
}

/* ---------------- 11. task lifetime (use-after-free hunters) ---------------- */

static void TestTaskLifetime(void)
{
    BeginSection("task lifetime");

    /* Thread tasks: kill zombies, close handles, let the reaper run, repeat. */
    int clean = 0;
    for (int i = 0; i < 12; i++) {
        Worker *w = WorkerStart(ArgToExit, (void *)(uintptr_t)i);
        if (!w)
            continue;
        TaskWaitResult tw = FormatToTaskWait(WaitOn(w->task, 2000));
        bool ok = tw.status == ZUZU_OK && tw.value == i;
        ok &= KillTask(w->task) == ZUZU_OK;
        ok &= KillTask(w->task) == ZUZU_OK;
        SysCloseHandle(w->task);
        UnmapMem(w->stack);
        w->used = false;
        clean += ok;
        if (i % 3 == 2)
            Sleep(30); /* let the reaper free what we just killed, mid-loop */
    }
    CheckEq(clean, 12, "kill a zombie thread task twice, then close it, 12 times");
    SleepAndSettle();
    Worker *after = WorkerStart(ArgToExit, (void *)(uintptr_t)7);
    CheckEq(after ? WorkerJoin(after) : -1, 7,
            "task slots still work after the reaper freed the killed ones");

    /* Kitten tasks: exit, then kill the zombie, then tear the Space down. */
    for (int i = 0; i < 6; i++) {
        Kitten k;
        KittenCreate(&k, kCodeQuit42, sizeof(kCodeQuit42));
        KittenStart(&k, 0, 0);
        WaitOn(k.space, 2000);
        CheckEq(KillTask(k.task), ZUZU_OK, "kill the exited kitten's task");
        CheckEq(KillTask(k.task), ZUZU_OK, "and again");
        KittenFree(&k);
    }

    /* Faulted tasks: kill twice. */
    Kitten f;
    KittenCreate(&f, kCodeFaultData, sizeof(kCodeFaultData));
    KittenStart(&f, 0, 0);
    WaitOn(f.task, 2000);
    CheckEq(KillTask(f.task), ZUZU_OK, "kill a faulted task");
    CheckEq(KillTask(f.task), ZUZU_OK, "kill it again");
    CheckEq(ResumeTask(f.task), ERR_BADARG, "a killed task cannot be resumed");
    KittenFree(&f);
    SleepAndSettle();

    /* The reaper must still be healthy: churn tasks and check nothing leaked.
     * The warm-up runs the very same round so one-time allocations (slab
     * growth, page-table pages for the new mappings) land before the baseline. */
    uint32_t before = 0;
    for (int i = 0; i < 28; i++) {
        if (i == 3) {
            SleepAndSettle();
            before = PagesFree();
        }
        Worker *w = WorkerStart(ArgToExit, NULL);
        if (w) {
            WaitOn(w->task, 2000);
            KillTask(w->task);
            SysCloseHandle(w->task);
            UnmapMem(w->stack);
            w->used = false;
        }
        Kitten k;
        if (KittenCreate(&k, kCodeQuit42, sizeof(kCodeQuit42)) == ZUZU_OK) {
            KittenStart(&k, 0, 0);
            WaitOn(k.space, 2000);
            KillTask(k.task);
            KittenFree(&k);
        }
    }
    SleepAndSettle();
    CheckEq((int32_t)PagesFree(), (int32_t)before,
            "no free-page change after 25 kill-the-zombie rounds (after a 3-round warm-up)");
}

/* ---------------- 11b. many threads in one Space ---------------- */

typedef struct {
    uint32_t id;
    volatile int ready;
    volatile int go;
} ThreadProbe;

/* Writes a per-thread pattern into its own message buffer, sleeps while the
 * other threads do the same, then checks nobody scribbled over it and that
 * its TLS identifies it. */
static int32_t BufferOwner(void *p)
{
    ThreadProbe *t = p;
    uint8_t *buf = GetMessageBox();
    memset(buf, (int)(0x30 + t->id), 64);
    GetTls()->padding[0] = (uint8_t)t->id;
    t->ready = 1;
    while (!t->go)
        Sleep(5);
    for (int i = 0; i < 64; i++) {
        if (buf[i] != (uint8_t)(0x30 + t->id))
            return -1;
    }
    return GetTls()->padding[0] == (uint8_t)t->id ? (int32_t)t->id : -2;
}

static void TestManyThreads(void)
{
    BeginSection("many threads");

    enum { N = 12 }; /* more than one TCB page holds */
    static ThreadProbe probes[N];
    Worker *w[N];
    int started = 0;
    for (int i = 0; i < N; i++) {
        probes[i] = (ThreadProbe){.id = (uint32_t)i};
        w[i] = WorkerStart(BufferOwner, &probes[i]);
        started += w[i] != NULL;
    }
    CheckEq(started, N, "12 threads are alive in one Space at once");
    for (int i = 0; i < N; i++) {
        while (w[i] && !probes[i].ready)
            Sleep(5);
        probes[i].go = 1;
    }
    int good = 0;
    for (int i = 0; i < N; i++)
        good += w[i] && WorkerJoin(w[i]) == i;
    CheckEq(good, N, "each thread's message buffer and TLS stayed its own");
}

/* ---------------- 12. ipc stress ---------------- */

static uint32_t Lcg(uint32_t *state)
{
    *state = *state * 1664525u + 1013904223u;
    return *state >> 8;
}

typedef struct {
    Handle port;
    uint32_t seed;
    int rounds;
} StressJob;

/* Every round echoes a random-length, random-content payload and verifies all
 * of it, so a message buffer shared between threads or a stray copy fails. */
static int32_t StressClient(void *p)
{
    StressJob *j = p;
    int32_t bad = 0;
    uint8_t body[MSG_BUF_SIZE];
    for (int r = 0; r < j->rounds; r++) {
        uint32_t len = Lcg(&j->seed) % (MSG_BUF_SIZE - 4 + 1);
        for (uint32_t i = 0; i < len; i++)
            body[i] = (uint8_t)Lcg(&j->seed);
        SvcResult res = Rpc(j->port, OP_ECHO, body, len, -1);
        if (res.r0 != ZUZU_OK || (uint32_t)res.r1 != len) {
            bad++;
            continue;
        }
        const uint8_t *out = GetMessageBox();
        for (uint32_t i = 0; i < len; i++) {
            if (out[i] != (uint8_t)(body[i] ^ 0xFF)) {
                bad++;
                break;
            }
        }
    }
    return bad;
}

typedef struct {
    Handle a, b;
    int rounds;
} PingJob;

static int32_t Ponger(void *p)
{
    PingJob *j = p;
    int n = 0;
    for (int i = 0; i < j->rounds; i++) {
        if (FormatToEventWait(WaitOn(j->a, 2000)).status != ZUZU_OK)
            break;
        Signal(j->b, 1, false);
        n++;
    }
    return n;
}

static int32_t OrderedCaller(void *p)
{
    CallerJob *j = p;
    uint32_t idx = j->op;
    SvcResult r = Rpc(j->port, 0, &idx, sizeof(idx), -1);
    return (Err)r.r0;
}

static void TestStress(void)
{
    BeginSection("ipc stress");

    Server srv = {.port = SysCreatePort(), .ev = -1};
    Worker *sw = WorkerStart(RunServer, &srv);

    StressJob solo = {.port = srv.port, .seed = 1, .rounds = 300};
    CheckEq(StressClient(&solo), 0, "300 random-size echo round trips, all bytes verified");

    StressJob jobs[3] = {
        {.port = srv.port, .seed = 11, .rounds = 120},
        {.port = srv.port, .seed = 22, .rounds = 120},
        {.port = srv.port, .seed = 33, .rounds = 120},
    };
    Worker *cw[3];
    for (int i = 0; i < 3; i++)
        cw[i] = WorkerStart(StressClient, &jobs[i]);
    int bad = 0;
    for (int i = 0; i < 3; i++)
        bad += cw[i] ? WorkerJoin(cw[i]) : 1;
    CheckEq(bad, 0,
            "three concurrent clients never see each other's data (per-thread message buffers)");

    SysCloseHandle(srv.port);
    WorkerJoin(sw);

    /* Queued callers are served in arrival order. */
    Handle port = SysCreatePort();
    CallerJob order[4];
    Worker *ow[4];
    for (int i = 0; i < 4; i++) {
        order[i] = (CallerJob){.port = port, .op = (uint32_t)i};
        ow[i] = WorkerStart(OrderedCaller, &order[i]);
        Sleep(30);
    }
    int in_order = 0;
    for (int i = 0; i < 4; i++) {
        PortWaitResult r = FormatToPortWait(WaitOn(port, 2000));
        uint32_t idx = 99;
        if (r.status == ZUZU_OK && r.xlen >= 8)
            memcpy(&idx, (uint8_t *)GetMessageBox() + 4, 4);
        in_order += (r.status == ZUZU_OK && idx == (uint32_t)i);
        Reply(0, -1);
    }
    CheckEq(in_order, 4, "four queued callers are received in FIFO order");
    int served = 0;
    for (int i = 0; i < 4; i++)
        served += ow[i] && WorkerJoin(ow[i]) == ZUZU_OK;
    CheckEq(served, 4, "and every one of them was replied to");
    SysCloseHandle(port);

    /* Event ping-pong: no lost wakeups in either direction. */
    PingJob ping = {.a = SysCreateEvent(), .b = SysCreateEvent(), .rounds = 300};
    Worker *pw = WorkerStart(Ponger, &ping);
    int done = 0;
    for (int i = 0; i < 300; i++) {
        Signal(ping.a, 1, false);
        if (FormatToEventWait(WaitOn(ping.b, 2000)).status != ZUZU_OK)
            break;
        done++;
    }
    CheckEq(done, 300, "300 event ping-pong rounds without a lost wakeup");
    CheckEq(WorkerJoin(pw), 300, "the other side saw all 300");
    SysCloseHandle(ping.a);
    SysCloseHandle(ping.b);
}

/* ---------------- 13. leaks ---------------- */

static void LeakRound(void)
{
    Kitten k;
    if (KittenCreate(&k, kCodeLoop, sizeof(kCodeLoop)) == ZUZU_OK) {
        KittenStart(&k, 0, 0);
        Yield();
        KittenFree(&k);
    }
    Handle p = SysCreatePort();
    Handle e = SysCreateEvent();
    Handle m = CreateMem(2, 0);
    uint8_t *v = MapMem(m, 0, PROT_RW);
    memset((void *)v, 3, 8192);
    SysCloseHandle(m);
    SysCloseHandle(e);
    SysCloseHandle(p);
    Worker *w = WorkerStart(ArgToExit, NULL);
    if (w)
        WorkerJoin(w);
}

static void TestLeaks(void)
{
    BeginSection("leaks");

    LeakRound(); /* warm-up: lazy one-time kernel allocations land here */
    LeakRound();
    SleepAndSettle();
    uint32_t before = PagesFree();
    for (int i = 0; i < 15; i++)
        LeakRound();
    SleepAndSettle();
    uint32_t after = PagesFree();
    CheckEq((int32_t)after, (int32_t)before,
            "free pages unchanged after 15 Space/Task/Port/Event/Mem rounds");
    if (before != after)
        UserspaceDebugLog("zztest: leak delta = %d pages", (int)before - (int)after);
}

/* ---------------- main ---------------- */

#define PASSES 3

static void TestMsg(void)
{
    BeginSection("msg writer and reader");

    typedef struct {
        uint32_t a;
        uint16_t b;
        uint16_t c;
    } Pair;

    MsgWriter w;
    InitMsgWriter(&w);
    Pair pair = {.a = 0xA1A2A3A4u, .b = 0x1234, .c = 0x5678};
    PutMsgU32(&w, 0xDEADBEEFu);
    PutMsgByte(&w, 7);
    AlignMsgWriter(&w, 4);
    PutMsgU16(&w, 0xBEEF);
    PutMsgU64(&w, 0x0102030405060708ull);
    PutMsgStr(&w, "hello");
    PutMsgObj(&w, pair);
    Check(IsMsgWriterOk(&w), "a message that fits leaves the writer ok");
    CheckEq((int32_t)GetMsgWriterLen(&w), 4 + 1 + 3 + 2 + 8 + 6 + 8,
            "the writer reports its length");

    MsgReader r;
    InitMsgReader(&r, GetMsgWriterLen(&w));
    CheckEq((int32_t)GetMsgU32(&r), (int32_t)0xDEADBEEFu, "U32 round-trips");
    CheckEq(GetMsgByte(&r), 7, "byte round-trips");
    AlignMsgReader(&r, 4);
    CheckEq(GetMsgU16(&r), 0xBEEF, "U16 round-trips after alignment");
    uint64_t big = GetMsgU64(&r);
    Check(big == 0x0102030405060708ull, "U64 round-trips");
    const char *str = GetMsgStr(&r);
    Check(str && strcmp(str, "hello") == 0, "a string round-trips");
    Pair back = {0};
    Check(GetMsgObj(&r, back), "a struct is read back");
    Check(back.a == pair.a && back.b == pair.b && back.c == pair.c, "the struct round-trips");
    CheckEq((int32_t)GetMsgReaderLeft(&r), 0, "nothing is left over");
    Check(IsMsgReaderOk(&r), "the reader stayed ok");

    CheckEq((int32_t)GetMsgU32(&r), 0, "reading past the end returns 0");
    Check(!IsMsgReaderOk(&r), "reading past the end sets the error flag");
    Check(GetMsgStr(&r) == NULL, "a failed reader returns no string");

    InitMsgWriter(&w);
    uint8_t blob[MSG_BUF_SIZE];
    memset(blob, 0x5A, sizeof(blob));
    PutMsgBytes(&w, blob, MSG_BUF_SIZE);
    Check(IsMsgWriterOk(&w), "filling the buffer exactly is fine");
    PutMsgByte(&w, 1);
    Check(!IsMsgWriterOk(&w), "one byte too many overflows");
    CheckEq((int32_t)GetMsgWriterLen(&w), MSG_BUF_SIZE, "an overflow does not advance the cursor");
    PutMsgU32(&w, 1);
    Check(!IsMsgWriterOk(&w), "the overflow flag is sticky");

    InitMsgWriter(&w);
    PutMsgBytes(&w, blob, MSG_BUF_SIZE - 3);
    PutMsgStr(&w, "abc");
    Check(!IsMsgWriterOk(&w), "a string whose NUL does not fit overflows");

    memset(GetMessageBox(), 'x', MSG_BUF_SIZE);
    InitMsgReader(&r, 16);
    Check(GetMsgStr(&r) == NULL, "a string with no NUL inside the message is rejected");
    Check(!IsMsgReaderOk(&r), "and sets the error flag");

    InitMsgReader(&r, MSG_BUF_SIZE + 1);
    Check(!IsMsgReaderOk(&r), "a length beyond the buffer is an error");
    InitMsgReader(&r, MSG_BUF_SIZE);
    Check(IsMsgReaderOk(&r), "a full-buffer length is fine");

    InitMsgWriter(&w);
    PutMsgByte(&w, 1);
    AlignMsgWriter(&w, 8);
    CheckEq((int32_t)GetMsgWriterLen(&w), 8, "AlignMsgWriter pads to the boundary");
    AlignMsgWriter(&w, 8);
    CheckEq((int32_t)GetMsgWriterLen(&w), 8, "an aligned cursor is left alone");

    Handle port = SysCreatePort();
    uint32_t zero = 0;
    CheckEq(GetMsgCallStatus(port, &zero, MSG_BUF_SIZE + 1, -1, NULL), ERR_OVERFLOW,
            "GetMsgCallStatus rejects an oversized request");
    SysCloseHandle(port);
}

static volatile int g_srv_got;
static Handle g_srv_port;

static int32_t SrvOnce(void *arg)
{
    (void)arg;
    PortWaitResult r = FormatToPortWait(WaitOn(g_srv_port, 5000));
    if (r.status != ZUZU_OK)
        return r.status;
    g_srv_got = 1;
    Reply(0, -1);
    return 0;
}

static int32_t HardeningCaller(void *arg)
{
    (void)arg;
    return CallPort(g_srv_port, 0, -1, NULL, NULL);
}

static void TestHardening(void)
{
    BeginSection("hardening");

    static Handle fill[1200];
    int held = 0;
    while (held < 1200) {
        Handle h = SysCreateEvent();
        if (h < 0)
            break;
        fill[held++] = h;
    }
    Check(held > 0 && held < 1200, "the handle table fills up");
    CheckEq(CreateSpace("zz-full"), ERR_NOMEM, "CreateSpace with a full handle table -> NOMEM");
    CheckEq(CreateSpace("zz-full"), ERR_NOMEM, "and again, nothing was left behind");
    for (int i = 0; i < held; i++)
        SysCloseHandle(fill[i]);
    Handle sp = CreateSpace("zz-roomy");
    Check(sp >= 0, "CreateSpace works once there is room");
    DestroyHandle(sp);

    Handle ev = SysCreateEvent();
    SvcResult noxfer = SysDuplicateHandle(ev, PERM_WAIT | PERM_SEND, MARKER_NONE);
    SvcResult xfer = SysDuplicateHandle(ev, PERM_WAIT | PERM_SEND | PERM_TXFR, MARKER_NONE);
    sp = CreateSpace("zz-grant");
    CheckEq(SysGrantHandle((Handle)noxfer.r1, sp, PERM_ALL).r0, ERR_NOPERM,
            "Grant without PERM_TXFR -> NOPERM");
    CheckEq(SysGrantHandle((Handle)xfer.r1, sp, PERM_ALL).r0, ZUZU_OK, "Grant with PERM_TXFR");
    DestroyHandle(sp);
    SysCloseHandle((Handle)noxfer.r1);
    SysCloseHandle((Handle)xfer.r1);
    SysCloseHandle(ev);

    Handle churn = SysCreateEvent();
    int ok = 1;
    for (int i = 0; i < 3000; i++) {
        SysCloseHandle(churn);
        churn = SysCreateEvent();
        ok &= churn >= 0;
    }
    Check(ok, "handles stay valid across heavy slot reuse");
    SysCloseHandle(churn);

    g_srv_got = 0;
    g_srv_port = SysCreatePort();
    Worker *srv = WorkerStart(SrvOnce, NULL);
    Sleep(20);
    CheckEq(SuspendTask(srv->task), ZUZU_OK, "suspend a receiver blocked on a port");
    Worker *cl = WorkerStart(HardeningCaller, NULL);
    Sleep(30);
    CheckEq(g_srv_got, 0, "a call does not switch to a suspended receiver");
    CheckEq(ResumeTask(srv->task), ZUZU_OK, "resume the receiver");
    CheckEq(WorkerJoin(srv), 0, "the receiver then takes the call");
    CheckEq(WorkerJoin(cl), 0, "and the caller gets its reply");
    CheckEq(g_srv_got, 1, "the receiver ran after the resume");
    SysCloseHandle(g_srv_port);
}

static volatile Err g_late_rc;

static int32_t SrvSlowThenFast(void *arg)
{
    (void)arg;
    PortWaitResult r = FormatToPortWait(WaitOn(g_srv_port, 5000));
    if (r.status != ZUZU_OK)
        return r.status;
    Sleep(200);
    g_late_rc = Reply(0, -1);
    r = FormatToPortWait(WaitOn(g_srv_port, 5000));
    if (r.status != ZUZU_OK)
        return r.status;
    Reply(0, -1);
    return 0;
}

static void TestCallTimeout(void)
{
    BeginSection("call timeout");

    g_srv_port = SysCreatePort();
    uint64_t t0 = NowMs();
    CheckEq(CallTimeout(g_srv_port, 0, -1, 60).r0, ERR_TIMEOUT, "a call nobody receives times out");
    uint64_t dt = NowMs() - t0;
    Check(dt + TickMs() >= 60 && dt < 400, "after about the timeout");
    CheckEq(WaitOnPort(g_srv_port, TIMEOUT_POLL).status, ERR_TIMEOUT,
            "the timed-out call left the port's queue");
    CheckEq(CallTimeout(g_srv_port, 0, -1, TIMEOUT_POLL).r0, ERR_TIMEOUT,
            "a call with TIMEOUT_POLL returns at once");
    CheckEq(WaitOnPort(g_srv_port, TIMEOUT_POLL).status, ERR_TIMEOUT, "and queues nothing");

    g_late_rc = ZUZU_OK;
    Worker *srv = WorkerStart(SrvSlowThenFast, NULL);
    Sleep(20);
    CheckEq(CallTimeout(g_srv_port, 0, -1, 60).r0, ERR_TIMEOUT,
            "a call the server holds too long times out");
    CheckEq(CallTimeout(g_srv_port, 0, -1, 3000).r0, ZUZU_OK,
            "the next call gets its own reply");
    CheckEq(WorkerJoin(srv), 0, "the server finishes both");
    Check(g_late_rc != ZUZU_OK, "the late reply to the timed-out call is refused");

    g_srv_got = 0;
    Worker *quick = WorkerStart(SrvOnce, NULL);
    Sleep(20);
    CheckEq(CallTimeout(g_srv_port, 0, -1, 100).r0, ZUZU_OK, "a reply inside the timeout is OK");
    CheckEq(WorkerJoin(quick), 0, "the server returns");
    Handle ev = SysCreateEvent();
    t0 = NowMs();
    CheckEq(WaitOn(ev, 300).r0, ERR_TIMEOUT, "a later wait still times out");
    dt = NowMs() - t0;
    Check(dt + TickMs() >= 300, "and is not cut short by the answered call's timer");
    SysCloseHandle(ev);
    SysCloseHandle(g_srv_port);
}

static void TestMapPerms(void)
{
    BeginSection("map permissions");

    Handle mem = CreateMem(2, 0);
    SvcResult ro = SysDuplicateHandle(mem, PERM_MAP, MARKER_NONE);
    SvcResult rw = SysDuplicateHandle(mem, PERM_MAP | PERM_WRITE, MARKER_NONE);
    SvcResult rx = SysDuplicateHandle(mem, PERM_MAP | PERM_EXEC, MARKER_NONE);

    CheckEq(PtrErr(MapMem((Handle)ro.r1, 0, PROT_RW)), ERR_NOPERM, "writable map needs PERM_WRITE");
    CheckEq(PtrErr(MapMem((Handle)ro.r1, 0, PROT_READ | PROT_EXEC)), ERR_NOPERM,
            "executable map needs PERM_EXEC");
    CheckEq(PtrErr(MapMem((Handle)rw.r1, 0, PROT_READ | PROT_EXEC)), ERR_NOPERM,
            "PERM_WRITE alone does not allow executable");
    CheckEq(PtrErr(MapMem((Handle)rx.r1, 0, PROT_RW)), ERR_NOPERM,
            "PERM_EXEC alone does not allow writable");
    CheckEq(PtrErr(MapMem(mem, 0, PROT_READ | PROT_WRITE | PROT_EXEC)), ERR_BADARG,
            "a writable and executable map -> BADARG");
    CheckEq(PtrErr(MapAnonMem(4096, 0, PROT_READ | PROT_WRITE | PROT_EXEC)), ERR_BADARG,
            "also for anonymous memory");

    uint8_t *p = MapMem((Handle)ro.r1, 0, PROT_READ);
    Check(!IsErrPtr(p), "a read-only map needs only PERM_MAP");
    CheckEq(ProtectMem((VirtAddr)p, 4096, PROT_READ | PROT_WRITE), ERR_NOPERM,
            "Protect cannot raise a read-only object mapping to writable");
    CheckEq(ProtectMem((VirtAddr)p, 4096, PROT_READ | PROT_EXEC), ERR_NOPERM, "or to executable");
    CheckEq(UnmapMem(p), ZUZU_OK, "unmap it");

    p = MapMem((Handle)rw.r1, 0, PROT_RW);
    Check(!IsErrPtr(p), "a writable map with PERM_WRITE");
    p[0] = 1;
    p[4096] = 1;
    CheckEq(ProtectMem((VirtAddr)p, 4096, PROT_READ), ERR_BADARG,
            "Protect of part of an object mapping -> BADARG");
    CheckEq(ProtectMem((VirtAddr)p + 4096, 4096, PROT_READ), ERR_BADARG,
            "also when the part ends where the mapping ends");
    CheckEq(RestrictHandle((Handle)rw.r1, PERM_MAP), ERR_BUSY,
            "Restrict cannot drop PERM_WRITE while the mapping is writable");
    CheckEq(ProtectMem((VirtAddr)p, 8192, PROT_READ), ZUZU_OK,
            "Protect can lower the whole mapping");
    CheckEq(ProtectMem((VirtAddr)p, 8192, PROT_READ | PROT_EXEC), ERR_NOPERM,
            "but not add execute the handle never had");
    CheckEq(RestrictHandle((Handle)rw.r1, PERM_MAP), ZUZU_OK,
            "once the mapping is read-only, PERM_WRITE can be dropped");
    CheckEq(ProtectMem((VirtAddr)p, 8192, PROT_RW), ERR_NOPERM,
            "and the mapping can no longer be made writable (sealed)");
    CheckEq(RestrictHandle((Handle)rw.r1, 0), ERR_BUSY,
            "Restrict cannot drop PERM_MAP while the handle is mapped");
    CheckEq(UnmapMem(p), ZUZU_OK, "unmap it");
    CheckEq(RestrictHandle((Handle)rw.r1, 0), ZUZU_OK, "after unmapping, PERM_MAP can be dropped");

    p = MapMem((Handle)rx.r1, 0, PROT_READ | PROT_EXEC);
    Check(!IsErrPtr(p), "an executable map with PERM_EXEC");
    CheckEq(RestrictHandle((Handle)rx.r1, PERM_MAP), ERR_BUSY,
            "Restrict cannot drop PERM_EXEC while the mapping is executable");
    CheckEq(UnmapMem(p), ZUZU_OK, "unmap it");

    SvcResult spare = SysDuplicateHandle(mem, PERM_MAP | PERM_WRITE, MARKER_NONE);
    CheckEq(RestrictHandle((Handle)spare.r1, PERM_WAIT), ZUZU_OK,
            "a memory handle that is not mapped can drop PERM_MAP");
    SysCloseHandle((Handle)spare.r1);
    Handle rev = SysCreateEvent();
    CheckEq(RestrictHandle(rev, PERM_WAIT), ZUZU_OK, "an event can drop PERM_MAP");
    SysCloseHandle(rev);

    uint8_t *a = MapAnonMem(4096, 0, PROT_RW);
    a[0] = 1;
    CheckEq(ProtectMem((VirtAddr)a, 4096, PROT_READ | PROT_EXEC), ZUZU_OK,
            "anonymous memory can switch from writable to executable");
    CheckEq(ProtectMem((VirtAddr)a, 4096, PROT_RW), ZUZU_OK, "and back");
    CheckEq(ProtectMem((VirtAddr)a, 4096, PROT_READ | PROT_WRITE | PROT_EXEC), ERR_BADARG,
            "but never both at once");
    UnmapMem(a);

    Handle sp = CreateSpace("zz-perms");
    CheckEq(InjectMemObj(sp, (Handle)ro.r1, USER_ELF_BASE, 0, 4096, PROT_RW), ERR_NOPERM,
            "injectobj of a writable mapping needs PERM_WRITE");
    CheckEq(InjectMemObj(sp, (Handle)ro.r1, USER_ELF_BASE, 0, 4096, PROT_READ | PROT_EXEC),
            ERR_NOPERM, "injectobj of an executable mapping needs PERM_EXEC");
    CheckEq(InjectMemObj(sp, (Handle)ro.r1, USER_ELF_BASE, 0, 4096, PROT_READ), ZUZU_OK,
            "a read-only injectobj needs only PERM_MAP");
    CheckEq(InjectMemObj(sp, (Handle)rx.r1, USER_ELF_BASE + 4096, 0, 4096, PROT_READ | PROT_EXEC),
            ZUZU_OK, "an executable injectobj with PERM_EXEC");
    DestroyHandle(sp);

    uint8_t *a2 = MapAnonMem(8192, 0, PROT_RW);
    CheckEq(ProtectMem((VirtAddr)a2, 4096, PROT_READ), ERR_BADARG,
            "Protect of part of an anonymous mapping -> BADARG");
    CheckEq(ProtectMem((VirtAddr)a2, 8192, PROT_READ), ZUZU_OK,
            "an untouched anonymous mapping can be protected");
    Check(a2[4096] == 0, "a page faulted in after Protect is readable");
    CheckEq(ProtectMem((VirtAddr)a2, 8192, PROT_RW), ZUZU_OK, "and can be made writable again");
    a2[0] = 1; a2[4096] = 1;
    Check(a2[0] == 1 && a2[4096] == 1, "pages faulted in later use the region's current prot");
    UnmapMem(a2);

    SysCloseHandle((Handle)ro.r1);
    SysCloseHandle((Handle)rw.r1);
    SysCloseHandle((Handle)rx.r1);
    SysCloseHandle(mem);
}

static void TestBoundBits(void)
{
    BeginSection("event bit reuse");

    Handle ev = SysCreateEvent();
    Handle p1 = SysCreatePort();
    CheckEq(Bind(EVENT_PORT, ev, p1, 3), ZUZU_OK, "bind a port to bit 3");
    CheckEq(Signal(ev, 1u << 3, false), ERR_NOPERM, "a bound bit cannot be signalled");
    CheckEq(Bind(EVENT_PORT, ev, p1, 5), ZUZU_OK, "rebind the same port to bit 5");
    CheckEq(Signal(ev, 1u << 3, false), ZUZU_OK, "bit 3 is free again after the rebind");
    CheckEq(Signal(ev, 1u << 5, false), ERR_NOPERM, "bit 5 is bound now");
    WaitOn(ev, TIMEOUT_POLL);
    SysCloseHandle(p1);
    CheckEq(Signal(ev, 1u << 5, false), ZUZU_OK, "bit 5 is free once the port is gone");
    WaitOn(ev, TIMEOUT_POLL);

    Handle p2 = SysCreatePort();
    Handle p3 = SysCreatePort();
    Bind(EVENT_PORT, ev, p2, 7);
    Bind(EVENT_PORT, ev, p3, 7);
    SysCloseHandle(p2);
    CheckEq(Signal(ev, 1u << 7, false), ERR_NOPERM, "a bit two objects share stays bound");
    SysCloseHandle(p3);
    CheckEq(Signal(ev, 1u << 7, false), ZUZU_OK, "and frees when the last one goes");
    WaitOn(ev, TIMEOUT_POLL);
    SysCloseHandle(ev);
}

/* ---------------- recursive events (#50) ---------------- */

/* Blocks on the event in arg for up to 2 s; returns the bits it got, or the error. */
static int32_t RecWaitThread(void *arg)
{
    EventWaitResult r = FormatToEventWait(WaitOn((Handle)(intptr_t)arg, 2000));
    return r.status == ZUZU_OK ? (int32_t)r.bits : r.status;
}

static void TestRecursiveEvents(void)
{
    BeginSection("recursive events");
    EventWaitResult r;

    /* A child's bits raise the parent's bound bit; the bits stay in the child. */
    Handle p = SysCreateEvent();
    Handle c = SysCreateEvent();
    CheckEq(Bind(EVENT_EVENT, p, c, 3), ZUZU_OK, "bind a child event to bit 3 of a parent");
    CheckEq(Signal(c, 0x5, false), ZUZU_OK, "signal the child");
    r = FormatToEventWait(WaitOn(p, TIMEOUT_POLL));
    CheckEq(r.status, ZUZU_OK, "the parent is raised");
    CheckEq(r.bits, 1u << 3, "on the bound bit");
    r = FormatToEventWait(WaitOn(c, TIMEOUT_POLL));
    CheckEq(r.bits, 0x5, "the child still holds its bits");
    CheckEq(WaitOn(p, TIMEOUT_POLL).r0, ERR_TIMEOUT, "an empty child leaves the parent quiet");
    CheckEq(Signal(p, 1u << 3, false), ERR_NOPERM, "the bound parent bit cannot be signalled");

    /* Level-triggered: a partial take from the child re-raises the parent. */
    Signal(c, 0x5, false);
    WaitOn(p, TIMEOUT_POLL);
    r = WaitOnEvent(c, TIMEOUT_POLL, 0x1, false);
    CheckEq(r.bits, 0x1, "a masked wait takes part of the child");
    r = FormatToEventWait(WaitOn(p, TIMEOUT_POLL));
    CheckEq(r.bits, 1u << 3, "the bits left behind raise the parent again");
    WaitOn(c, TIMEOUT_POLL);
    CheckEq(WaitOn(p, TIMEOUT_POLL).r0, ERR_TIMEOUT, "once drained, the parent stays quiet");

    /* A task blocked on the parent is woken by a signal on the child. */
    Worker *w = WorkerStart(RecWaitThread, (void *)(intptr_t)p);
    Sleep(20);
    Signal(c, 0x2, false);
    CheckEq(WorkerJoin(w), (int32_t)(1u << 3), "a blocked parent waiter wakes on the child's signal");
    WaitOn(c, TIMEOUT_POLL);

    /* A direct waiter on the child takes everything: the parent is not raised for nothing. */
    w = WorkerStart(RecWaitThread, (void *)(intptr_t)c);
    Sleep(20);
    Signal(c, 0x8, false);
    CheckEq(WorkerJoin(w), 0x8, "a direct waiter on the child takes the bits");
    CheckEq(WaitOn(p, TIMEOUT_POLL).r0, ERR_TIMEOUT, "and the parent is not raised");

    /* A child that already has bits raises the parent at Bind. */
    Handle p2 = SysCreateEvent();
    Signal(c, 0x10, false);
    CheckEq(Bind(EVENT_EVENT, p2, c, 0), ZUZU_OK, "bind a child that already has bits");
    r = FormatToEventWait(WaitOn(p2, TIMEOUT_POLL));
    CheckEq(r.bits, 1u << 0, "the parent is raised at once");
    r = FormatToEventWait(WaitOn(p, TIMEOUT_POLL));
    CheckEq(r.bits, 1u << 3, "every parent of the child is raised");
    WaitOn(c, TIMEOUT_POLL);

    /* Two layers only. */
    Handle q = SysCreateEvent();
    Handle x = SysCreateEvent();
    CheckEq(Bind(EVENT_EVENT, p, p, 1), ERR_BADARG, "an event cannot be its own child");
    CheckEq(Bind(EVENT_EVENT, q, p, 1), ERR_BADARG, "a parent cannot become a child");
    CheckEq(Bind(EVENT_EVENT, c, x, 1), ERR_BADARG, "a child cannot become a parent");
    Handle port = SysCreatePort();
    CheckEq(Bind(EVENT_EVENT, p, port, 1), ERR_BADTYPE, "the child must be an event");
    SvcResult send_only = SysDuplicateHandle(x, PERM_SEND, MARKER_NONE);
    CheckEq(Bind(EVENT_EVENT, q, (Handle)send_only.r1, 1), ERR_NOPERM,
            "the child handle needs PERM_WAIT");
    CheckEq(Bind(EVENT_EVENT, q, x, 31), ERR_BADARG, "bit 31 -> BADARG");
    SysCloseHandle((Handle)send_only.r1);
    SysCloseHandle(port);

    /* One child takes at most OBSERVER_LIMIT parents. */
    Handle f[OBSERVER_LIMIT + 1];
    for (int i = 0; i <= OBSERVER_LIMIT; i++)
        f[i] = SysCreateEvent();
    for (int i = 0; i < OBSERVER_LIMIT; i++)
        Bind(EVENT_EVENT, f[i], x, 2);
    CheckEq(Bind(EVENT_EVENT, f[OBSERVER_LIMIT], x, 2), ERR_NOMEM, "one parent past the limit -> NOMEM");
    Signal(x, 0x1, false);
    bool all_parents = true;
    for (int i = 0; i < OBSERVER_LIMIT; i++)
        all_parents =
            all_parents && FormatToEventWait(WaitOn(f[i], TIMEOUT_POLL)).bits == (1u << 2);
    Check(all_parents, "all the parents are raised");
    WaitOn(x, TIMEOUT_POLL);
    for (int i = 0; i <= OBSERVER_LIMIT; i++)
        SysCloseHandle(f[i]);

    /* Destroying the child raises its parents; the child then reports DEAD. */
    SvcResult keep = SysDuplicateHandle(c, PERM_WAIT, MARKER_NONE);
    CheckEq(DestroyHandle(c), ZUZU_OK, "the owner destroys the child");
    r = FormatToEventWait(WaitOn(p, TIMEOUT_POLL));
    CheckEq(r.bits, 1u << 3, "its parent is raised");
    CheckEq(WaitOn((Handle)keep.r1, TIMEOUT_POLL).r0, ERR_DEAD, "and the child is DEAD");
    SysCloseHandle((Handle)keep.r1);
    WaitOn(p2, TIMEOUT_POLL);
    CheckEq(Signal(p, 1u << 3, false), ZUZU_OK, "the parent bit is free once the child is gone");
    WaitOn(p, TIMEOUT_POLL);

    /* With its child gone, a former parent may become a child. */
    CheckEq(Bind(EVENT_EVENT, q, p, 4), ZUZU_OK, "a former parent can become a child");

    SysCloseHandle(q);
    SysCloseHandle(x);
    SysCloseHandle(p2);
    SysCloseHandle(p);

    /* No leaks across bind/signal/destroy rounds. */
    for (int round = 0; round < 25; round++) {
        if (round == 3) {
            SleepAndSettle();
            g_section_pages = PagesFree();
        }
        Handle rp = SysCreateEvent();
        Handle rc = SysCreateEvent();
        Bind(EVENT_EVENT, rp, rc, 1);
        Signal(rc, 0x3, false);
        WaitOn(rp, TIMEOUT_POLL);
        SysCloseHandle(rc);
        SysCloseHandle(rp);
    }
    SleepAndSettle();
    CheckEq((int32_t)PagesFree(), (int32_t)g_section_pages,
            "no free-page change after 22 bind/signal/close rounds");
}

/* ---------------- 2.2.1 fixes ---------------- */

static void TestReadOnlyCopyOut(void)
{
    BeginSection("copy-out to read-only pages");

    Kitten k;
    TaskRegs regs;
    KittenCreate(&k, kCodeCount, sizeof(kCodeCount));
    KittenStart(&k, 0, 0);
    Sleep(10);
    SuspendTask(k.task);

    static uint8_t before[96];
    memcpy(before, (const void *)SYSPAGE, sizeof(before));
    CheckEq(GetTaskRegs(k.task, (TaskRegs *)SYSPAGE), ERR_BADPTR,
            "GetRegs into the syspage -> BADPTR");
    Check(memcmp(before, (const void *)SYSPAGE, sizeof(before)) == 0,
          "the syspage is left unchanged");

    Handle mem = CreateMem(1, 0);
    uint8_t *rw = MapMem(mem, 0, PROT_RW);
    SvcResult dup = SysDuplicateHandle(mem, PERM_ALL, MARKER_NONE);
    const uint8_t *ro = MapMem((Handle)dup.r1, 0, PROT_READ);
    Check(!IsErrPtr(rw) && !IsErrPtr(ro), "map a shared object read-write and read-only");
    if (!IsErrPtr(rw) && !IsErrPtr(ro)) {
        memset(rw, 0x5A, 4096);
        CheckEq(((volatile const uint8_t *)ro)[0], 0x5A, "the read-only view is faulted in");
        CheckEq(GetTaskRegs(k.task, (TaskRegs *)(VirtAddr)ro), ERR_BADPTR,
                "GetRegs into a read-only shared mapping -> BADPTR");
        bool intact = true;
        for (size_t i = 0; i < sizeof(TaskRegs); i++)
            intact = intact && rw[i] == 0x5A;
        Check(intact, "the read-only mapping is left unchanged");
        CheckEq(GetTaskRegs(k.task, (TaskRegs *)(VirtAddr)rw), ZUZU_OK,
                "GetRegs into the read-write view still works");
        UnmapMem((void *)ro);
        UnmapMem(rw);
    }
    CheckEq(GetTaskRegs(k.task, &regs), ZUZU_OK, "the caller survives and GetRegs still works");
    SysCloseHandle((Handle)dup.r1);
    SysCloseHandle(mem);
    KittenFree(&k);
}

/* r0 = a device handle, r1 = a mapping id; quit with ManageMemory(DMAADOPT, r0, r1)'s status */
#ifdef __aarch64__
static const uint32_t kCodeDmaAdopt[] = {0xAA0103E2, 0xAA0003E1, 0xD28000E0, SYS(SVC_MANAGEMEMORY),
                                         SYS(SVC_QUIT)};
#else
static const uint32_t kCodeDmaAdopt[] = {0xE1A02001, 0xE1A01000, 0xE3A00007, SYS(SVC_MANAGEMEMORY),
                                         SYS(SVC_QUIT)}; /* mov r2,r1; mov r1,r0; mov r0,#7 */
#endif

static void DmaUnmapIfMapped(Handle dev, DmaMapResult r)
{
    if (r.status == ZUZU_OK)
        UnmapDma(dev, r.id);
}

static void TestDmaAdoptRights(void)
{
    BeginSection("dma adopt rights");

    Handle dev = RequestAnyDevice();
    if (dev < 0) {
        UserspaceDebugLog("zztest: no device (%d), skipping dma adopt", (int)dev);
        return;
    }
    Handle buf = CreateMem(1, MEM_CONTIG);
    SvcResult ro = SysDuplicateHandle(buf, PERM_MAP | PERM_TXFR, MARKER_NONE);
    SvcResult noctl = SysDuplicateHandle(dev, PERM_MAP | PERM_WRITE | PERM_TXFR, MARKER_NONE);

    DmaMapResult to = MapDma(dev, (Handle)ro.r1, 0, 4096, DMA_TO_DEVICE);
    CheckEq(to.status, ZUZU_OK, "MapDma(TO_DEVICE) through a read-only handle");

    Handle adopted = AdoptDma((Handle)noctl.r1, to.id);
    CheckEq(adopted < 0 ? adopted : ZUZU_OK, ERR_NOPERM,
            "AdoptDma without PERM_CNTL on the device -> NOPERM");
    if (adopted >= 0)
        SysCloseHandle(adopted);
    adopted = AdoptDma(dev, to.id);
    Check(adopted >= 0, "AdoptDma with PERM_CNTL works");
    uint32_t adopted_perms = (uint32_t)QueryHandle(adopted, QUERY_PERMS).r1;
    CheckEq((int32_t)(adopted_perms & ~(uint32_t)(PERM_MAP | PERM_TXFR)), 0,
            "the adopted handle has no rights the mapping's handle lacked");
    SysCloseHandle(adopted);

    DmaMapResult rw = MapDma(dev, buf, 0, 4096, DMA_TO_DEVICE);
    Kitten k;
    KittenCreate(&k, kCodeDmaAdopt, sizeof(kCodeDmaAdopt));
    SvcResult g = SysGrantHandle(dev, k.space, PERM_MAP | PERM_CNTL);
    KittenStart(&k, (Register)g.r1, (Register)rw.id);
    SpaceWaitResult sw = FormatToSpaceWait(WaitOn(k.space, 2000));
    CheckEq(sw.exit_status, ZUZU_OK, "another Space adopts the mapping");
    SvcResult stamped = SysDuplicateHandle(buf, PERM_ALL, 0xD3A);
    CheckEq(QueryHandle((Handle)stamped.r1, QUERY_MARKER).r1, 0xD3A,
            "the creator still owns the buffer after a foreign AdoptDma");
    SysCloseHandle((Handle)stamped.r1);
    KittenFree(&k);

    DmaUnmapIfMapped(dev, rw);
    DmaUnmapIfMapped(dev, to);
    SysCloseHandle((Handle)noctl.r1);
    SysCloseHandle((Handle)ro.r1);
    SysCloseHandle(buf);
    SysCloseHandle(dev);
}

static void TestDmaMapRights(void)
{
    BeginSection("dma map rights");

    Handle dev = RequestAnyDevice();
    if (dev < 0) {
        UserspaceDebugLog("zztest: no device (%d), skipping dma map", (int)dev);
        return;
    }
    Handle buf = CreateMem(1, MEM_CONTIG);
    SvcResult ro = SysDuplicateHandle(buf, PERM_MAP | PERM_TXFR, MARKER_NONE);
    SvcResult noctl = SysDuplicateHandle(dev, PERM_MAP | PERM_WRITE | PERM_TXFR, MARKER_NONE);

    DmaMapResult r = MapDma(dev, (Handle)ro.r1, 0, 4096, DMA_FROM_DEVICE);
    CheckEq(r.status, ERR_NOPERM, "MapDma(FROM_DEVICE) without PERM_WRITE -> NOPERM");
    DmaUnmapIfMapped(dev, r);
    r = MapDma(dev, (Handle)ro.r1, 0, 4096, DMA_BIDIRECTIONAL);
    CheckEq(r.status, ERR_NOPERM, "MapDma(BIDIRECTIONAL) without PERM_WRITE -> NOPERM");
    DmaUnmapIfMapped(dev, r);
    r = MapDma(dev, (Handle)ro.r1, 0, 4096, DMA_TO_DEVICE);
    CheckEq(r.status, ZUZU_OK, "MapDma(TO_DEVICE) without PERM_WRITE still works");
    DmaUnmapIfMapped(dev, r);
    r = MapDma(dev, buf, 0, 4096, DMA_FROM_DEVICE);
    CheckEq(r.status, ZUZU_OK, "MapDma(FROM_DEVICE) with PERM_WRITE works");
    DmaUnmapIfMapped(dev, r);
    r = MapDma((Handle)noctl.r1, buf, 0, 4096, DMA_TO_DEVICE);
    CheckEq(r.status, ERR_NOPERM, "MapDma without PERM_CNTL on the device -> NOPERM");
    DmaUnmapIfMapped(dev, r);

    SysCloseHandle((Handle)noctl.r1);
    SysCloseHandle((Handle)ro.r1);
    SysCloseHandle(buf);
    SysCloseHandle(dev);
}

static void TestSpaceDestroyRights(void)
{
    BeginSection("space destroy rights");

    Kitten k;
    KittenCreate(&k, kCodeLoop, sizeof(kCodeLoop));
    KittenStart(&k, 0, 0);
    SvcResult watch = SysDuplicateHandle(k.space, PERM_WAIT, MARKER_NONE);
    CheckEq(DestroyHandle((Handle)watch.r1), ERR_NOPERM,
            "Destroy through a PERM_WAIT-only Space handle -> NOPERM");
    CheckEq(QueryHandle((Handle)watch.r1, QUERY_TYPE).r1, ZH_SPACE, "the handle is not released");
    CheckEq(WaitOn(k.space, 50).r0, ERR_TIMEOUT, "the Space is still alive");
    CheckEq(SysCloseHandle((Handle)watch.r1), ZUZU_OK, "the watch handle can still be closed");
    KittenFree(&k);
}

static void TestUnansweredReceive(void)
{
    BeginSection("receive with an unanswered call");

    Handle p = SysCreatePort();
    CallerJob c1 = {.port = p, .op = OP_ECHO};
    Worker *w1 = WorkerStart(CallOnce, &c1);
    CheckEq(FormatToPortWait(WaitOn(p, 2000)).status, ZUZU_OK, "receive a call, leave it unanswered");
    CallerJob c2 = {.port = p, .op = OP_ECHO};
    Worker *w2 = WorkerStart(CallOnce, &c2);
    PortWaitResult second = FormatToPortWait(WaitOn(p, 2000));
    CheckEq(second.status, ZUZU_OK, "the next receive is delivered normally");
    CheckEq(WorkerJoin(w1), ERR_DEAD, "the unanswered caller gets DEAD");
    CheckEq(Reply(0, -1), ZUZU_OK, "the second call can be answered");
    CheckEq(WorkerJoin(w2), ZUZU_OK, "and its caller completes");
    CheckEq(WaitOn(p, TIMEOUT_POLL).r0, ERR_TIMEOUT, "with no call left, a poll times out");
    SysCloseHandle(p);
}

static void TestFaultObservers(void)
{
    BeginSection("faults reach space observers");

    Handle ev = SysCreateEvent();
    Kitten k;
    KittenCreate(&k, kCodeFaultData, sizeof(kCodeFaultData));
    CheckEq(Bind(EVENT_SPACE, ev, k.space, 6), ZUZU_OK, "a supervisor binds the kitten Space");
    SvcResult q = QueryHandle(k.space, QUERY_FAULTED);
    Check(q.r0 == ZUZU_OK && q.r1 == 0, "QUERY_FAULTED is 0 before the fault");
    KittenStart(&k, 0, 0);
    EventWaitResult r = FormatToEventWait(WaitOn(ev, 2000));
    CheckEq(r.status, ZUZU_OK, "the fault raises the supervisor's event");
    CheckEq((int32_t)r.bits, 1 << 6, "on the bound bit");
    q = QueryHandle(k.space, QUERY_FAULTED);
    Check(q.r0 == ZUZU_OK && q.r1 == 1, "QUERY_FAULTED reports the fault");
    CheckEq(WaitOn(k.space, 50).r0, ERR_TIMEOUT, "a faulted Space is not hollow");

    Handle late = SysCreateEvent();
    CheckEq(Bind(EVENT_SPACE, late, k.space, 2), ZUZU_OK, "bind after the fault");
    CheckEq((int32_t)FormatToEventWait(WaitOn(late, TIMEOUT_POLL)).bits, 1 << 2,
            "a late binding fires at once");
    CheckEq(QueryHandle(ev, QUERY_FAULTED).r0, ERR_BADTYPE, "QUERY_FAULTED on an event -> BADTYPE");
    KittenFree(&k);
    SysCloseHandle(late);
    SysCloseHandle(ev);
}

static uint32_t g_fault_then_sleep[16];

static void TestFaultedCount(void)
{
    BeginSection("faulted task accounting");

    memcpy(g_fault_then_sleep, kCodeFaultData, sizeof(kCodeFaultData));
    memcpy((uint8_t *)g_fault_then_sleep + sizeof(kCodeFaultData), kCodeSleepQuit,
           sizeof(kCodeSleepQuit));
    VirtAddr sleeper_pc = USER_ELF_BASE + sizeof(kCodeFaultData);

    for (int path = 0; path < 2; path++) {
        Kitten k;
        KittenCreate(&k, g_fault_then_sleep, sizeof(kCodeFaultData) + sizeof(kCodeSleepQuit));
        Handle sleeper = CreateTask(k.space);
        StartTask(sleeper, (void *)sleeper_pc, (void *)(USR_SP - 0x400), 0, 0);
        KittenStart(&k, 0, 0);
        CheckEq(FormatToTaskWait(WaitOn(k.task, 2000)).outcome, TASK_FAULTED, "one task faults");
        CheckEq((int32_t)QueryHandle(k.space, QUERY_FAULTED).r1, 1, "the Space is frozen");
        CheckEq(WaitOn(sleeper, 100).r0, ERR_TIMEOUT, "its sibling does not run while frozen");
        if (path == 0) {
            CheckEq(KillTask(k.task), ZUZU_OK, "kill the faulted task");
        } else {
            TaskRegs regs;
            GetTaskRegs(k.task, &regs);
            regs.pc = (Register)sleeper_pc;
            SetTaskRegs(k.task, &regs);
            CheckEq(ResumeTask(k.task), ZUZU_OK, "resume the faulted task elsewhere");
        }
        CheckEq((int32_t)QueryHandle(k.space, QUERY_FAULTED).r1, 0,
                path ? "resuming the only faulted task unfreezes"
                     : "killing the only faulted task unfreezes");
        CheckEq(FormatToTaskWait(WaitOn(sleeper, 2000)).value, 6, "and the sibling runs to the end");
        SysCloseHandle(sleeper);
        KittenFree(&k);
    }
}

static void TestMemMgmtRebind(void)
{
    BeginSection("memmgmt rebind");

    Handle ev = SysCreateEvent();
    CheckEq(BindMemMgmt(ev), ZUZU_OK, "subscribe an event to memory pressure");
    SleepAndSettle();
    uint32_t before = PagesFree();
    bool all_ok = true;
    for (int i = 0; i < 10000; i++)
        all_ok = all_ok && BindMemMgmt(ev) == ZUZU_OK;
    Check(all_ok, "binding the same event 10000 times succeeds");
    SleepAndSettle();
    CheckEq((int32_t)PagesFree(), (int32_t)before, "and the kernel heap does not grow");
    DestroyHandle(ev);
}

static void TestClosedEventObservers(void)
{
    BeginSection("closed events release bindings");

    Handle port = SysCreatePort();
    bool all_ok = true;
    for (int i = 0; i < 12; i++) {
        Handle e = SysCreateEvent();
        all_ok = all_ok && Bind(EVENT_PORT, e, port, 1) == ZUZU_OK;
        SysCloseHandle(e);
    }
    Check(all_ok, "a port keeps accepting bindings from short-lived events");

    Handle e = SysCreateEvent();
    SvcResult other = SysDuplicateHandle(e, PERM_WAIT, MARKER_NONE);
    Bind(EVENT_PORT, e, port, 3);
    SysCloseHandle(e);
    CheckEq(WaitOn((Handle)other.r1, TIMEOUT_POLL).r0, ERR_TIMEOUT,
            "an event with a handle left stays alive");
    SysCloseHandle((Handle)other.r1);

    Handle w = SysCreateEvent();
    SvcResult keep = SysDuplicateHandle(w, PERM_WAIT, MARKER_NONE);
    SysCloseHandle(w);
    CheckEq(WaitOn((Handle)keep.r1, TIMEOUT_POLL).r0, ERR_TIMEOUT,
            "closing one of two handles does not kill the event");
    SysCloseHandle((Handle)keep.r1);

    Handle irqless = SysCreateEvent();
    CheckEq(BindMemMgmt(irqless), ZUZU_OK, "subscribe an event to memory pressure");
    SysCloseHandle(irqless);
    Handle again = SysCreateEvent();
    CheckEq(BindMemMgmt(again), ZUZU_OK, "a new subscription after the old event was closed");
    SysCloseHandle(again);
    SysCloseHandle(port);
}

static void TestReplyStrayTimeout(void)
{
    BeginSection("reply with a stray timeout");

    Handle p = SysCreatePort();
    CallerJob c = {.port = p, .op = OP_ECHO};
    Worker *w = WorkerStart(CallOnce, &c);
    CheckEq(FormatToPortWait(WaitOn(p, 2000)).status, ZUZU_OK, "receive a call");
    CheckEq((Err)ArchInvokeSvc(SVC_REPLY, 0, -1, -1, 500), ZUZU_OK,
            "Reply without a receive port and with a timeout in r3 is a plain reply");
    CheckEq(WorkerJoin(w), ZUZU_OK, "and the caller is answered");

    w = WorkerStart(CallOnce, &c);
    CheckEq(FormatToPortWait(WaitOn(p, 2000)).status, ZUZU_OK, "receive another call");
    Ticket t = 0;
    CheckEq(Hold(&t), ZUZU_OK, "hold it");
    CheckEq(ReplyTo(t, 0, -1), ZUZU_OK, "reply by ticket still works");
    CheckEq(WorkerJoin(w), ZUZU_OK, "and that caller is answered too");
    SysCloseHandle(p);
}

static void TestStaleTicketHandle(void)
{
    BeginSection("tickets check the port handle");

    Handle p = SysCreatePort();
    SvcResult keep = SysDuplicateHandle(p, PERM_ALL, MARKER_NONE);
    CallerJob c1 = {.port = p, .op = OP_ECHO};
    Worker *w1 = WorkerStart(CallOnce, &c1);
    CheckEq(FormatToPortWait(WaitOn(p, 2000)).status, ZUZU_OK, "receive a call on the first port");
    Ticket old = 0;
    CheckEq(Hold(&old), ZUZU_OK, "hold it");
    SysCloseHandle(p);

    Handle q = SysCreatePort();
    CheckEq(HANDLE_INDEX_OF(q), HANDLE_INDEX_OF(p), "a new port lands in the freed slot");
    CallerJob c2 = {.port = q, .op = OP_ECHO};
    Worker *w2 = WorkerStart(CallOnce, &c2);
    CheckEq(FormatToPortWait(WaitOn(q, 2000)).status, ZUZU_OK, "receive a call on the new port");
    Ticket fresh = 0;
    CheckEq(Hold(&fresh), ZUZU_OK, "hold it too");

    Err rc = ReplyTo(old, 0, -1);
    Check(rc == ERR_BADHANDLE || rc == ERR_NOENT, "the old ticket is refused");
    CheckEq(ReplyTo(fresh, 0, -1), ZUZU_OK, "the new port's call was not answered by it");
    CheckEq(WorkerJoin(w2), ZUZU_OK, "its caller completes");

    SysCloseHandle((Handle)keep.r1);
    CheckEq(WorkerJoin(w1), ERR_DEAD, "the first caller dies with its port");
    SysCloseHandle(q);
}

static int32_t MaxSliceSelfThread(void *arg)
{
    (void)arg;
    int32_t bad = 0;
    if (SetTaskMaxTimeSlice(-1, 20000) != ZUZU_OK)
        bad |= 1;
    if (SetTaskTimeSlice(-1, 30000) != ERR_NOPERM)
        bad |= 2;
    if (SetTaskTimeSlice(-1, 20000) != ZUZU_OK)
        bad |= 4;
    if (SetTaskMaxTimeSlice(-1, 40000) != ERR_NOPERM)
        bad |= 8;
    Handle child = CreateTask(-1);
    if (SetTaskTimeSlice(child, 30000) != ERR_NOPERM)
        bad |= 16;
    if (SetTaskMaxTimeSlice(child, 30000) != ERR_NOPERM)
        bad |= 32;
    SysCloseHandle(child);
    return bad;
}

static void TestTimeSliceCap(void)
{
    BeginSection("timeslice ceiling");

    Handle t = CreateTask(-1);
    CheckEq(SetTaskMaxTimeSlice(t, 10000), ZUZU_OK, "cap another task's timeslice");
    CheckEq(SetTaskTimeSlice(t, 10001), ERR_NOPERM, "a timeslice above the cap -> NOPERM");
    CheckEq(SetTaskTimeSlice(t, 10000), ZUZU_OK, "a timeslice at the cap works");
    CheckEq(SetTaskTimeSlice(t, 5000), ZUZU_OK, "and one below it");
    CheckEq(SetTaskMaxTimeSlice(t, 50), ERR_BADARG, "a cap below TIMESLICE_MIN_US -> BADARG");
    CheckEq(SetTaskMaxTimeSlice(t, TIMESLICE_MAX_US), ZUZU_OK,
            "the creator can lift the cap again");
    SysCloseHandle(t);

    Worker *w = WorkerStart(MaxSliceSelfThread, NULL);
    CheckEq(WorkerJoin(w), 0, "a task cannot raise its own cap, and its children inherit it");
}

/* ---------------- pipes ---------------- */

#define PIPE_TEST_SIZE 4096u

static uint8_t PipePattern(size_t i) { return (uint8_t)((i * 7u) + 3u); }

typedef struct {
    PipeEnd *end;
    size_t total;
    size_t chunk;
} PipeJob;

/* Writes `total` pattern bytes through a (small) ring, blocking as needed. Returns 0 or an error. */
static int32_t PipeProducer(void *arg)
{
    PipeJob *j = arg;
    uint8_t buf[300];
    size_t sent = 0;
    while (sent < j->total) {
        size_t n = j->total - sent < j->chunk ? j->total - sent : j->chunk;
        for (size_t i = 0; i < n; i++)
            buf[i] = PipePattern(sent + i);
        int rc = WritePipe(j->end, buf, n, TIMEOUT_INFINITE);
        if (rc != (int)n)
            return rc < 0 ? rc : 1;
        sent += n;
    }
    ClosePipe(j->end);
    return 0;
}

static int32_t PipeBlockedReader(void *arg)
{
    PipeJob *j = arg;
    uint8_t buf[64];
    return ReadPipe(j->end, buf, sizeof(buf), TIMEOUT_INFINITE);
}

static int32_t PipeBlockedWriter(void *arg)
{
    PipeJob *j = arg;
    static uint8_t block[512];
    int total = 0;
    for (;;) {
        int rc = WritePipe(j->end, block, sizeof(block), TIMEOUT_INFINITE);
        if (rc < 0)
            return rc;
        total += rc;
        if (rc < (int)sizeof(block))
            return -1000 - total;
    }
}

static void TestPipes(void)
{
    BeginSection("pipes");

    PipeEnd w, r;
    CheckEq(CreatePipe(0, &w, &r), ERR_BADARG, "CreatePipe(size 0) -> BADARG");
    CheckEq(CreatePipe(100, &w, &r), ERR_BADARG, "CreatePipe(size 100) -> BADARG");
    CheckEq(CreatePipe(PIPE_SIZE_MIN + 1, &w, &r), ERR_BADARG, "CreatePipe(not a power of two) -> BADARG");
    CheckEq(CreatePipe(PIPE_SIZE_MAX * 2, &w, &r), ERR_BADARG, "CreatePipe(over the maximum) -> BADARG");
    CheckEq(CreatePipe(PIPE_TEST_SIZE, NULL, &r), ERR_BADARG, "CreatePipe(NULL writer) -> BADARG");

    CheckEq(CreatePipe(PIPE_TEST_SIZE, &w, &r), ZUZU_OK, "CreatePipe(4096)");
    CheckEq((int32_t)GetPipeAvail(&r), 0, "a new pipe has nothing to read");
    CheckEq((int32_t)GetPipeFree(&w), (int32_t)PIPE_TEST_SIZE, "and all of it free");
    Check(!IsPipePeerClosed(&w) && !IsPipePeerClosed(&r), "neither end sees the peer closed");

    uint8_t out[256], in[256];
    for (size_t i = 0; i < sizeof(out); i++)
        out[i] = PipePattern(i);
    CheckEq(ReadPipe(&r, in, sizeof(in), TIMEOUT_POLL), ERR_TIMEOUT,
            "polling an empty pipe -> TIMEOUT");
    uint64_t t0 = NowMs();
    CheckEq(ReadPipe(&r, in, sizeof(in), 40), ERR_TIMEOUT,
            "a timed read of an empty pipe -> TIMEOUT");
    Check(NowMs() - t0 + TickMs() >= 40, "and it waited the timeout");

    CheckEq(WritePipe(&w, out, sizeof(out), TIMEOUT_POLL), (int32_t)sizeof(out), "write 256 bytes");
    CheckEq((int32_t)GetPipeAvail(&r), (int32_t)sizeof(out), "the reader sees them");
    CheckEq((int32_t)GetPipeFree(&w), (int32_t)(PIPE_TEST_SIZE - sizeof(out)),
            "the writer's room shrank");
    memset(in, 0, sizeof(in));
    CheckEq(ReadPipe(&r, in, 100, TIMEOUT_POLL), 100, "read 100 of them");
    CheckEq(ReadPipe(&r, in + 100, sizeof(in) - 100, TIMEOUT_POLL), (int32_t)sizeof(in) - 100,
            "read the rest");
    Check(memcmp(in, out, sizeof(in)) == 0, "the bytes arrive intact and in order");

    CheckEq(WritePipe(&w, out, 0, TIMEOUT_POLL), 0, "writing 0 bytes -> 0");
    CheckEq(ReadPipe(&r, in, 0, TIMEOUT_POLL), 0, "reading into 0 bytes -> 0");
    CheckEq(ReadPipe(&w, in, 1, TIMEOUT_POLL), ERR_BADARG, "reading from the writer end -> BADARG");
    CheckEq(WritePipe(&r, out, 1, TIMEOUT_POLL), ERR_BADARG, "writing to the reader end -> BADARG");
    CheckEq(WritePipe(&w, NULL, 4, TIMEOUT_POLL), ERR_BADARG, "writing from NULL -> BADARG");

    /* Wrap-around: odd-sized transfers walk head and tail across the ring boundary many times. */
    bool wrap_ok = true;
    size_t pos = 0, rpos = 0;
    for (int round = 0; round < 200 && wrap_ok; round++) {
        size_t n = 37 + (size_t)((round * 11) % 200);
        uint8_t tmp[300];
        for (size_t i = 0; i < n; i++)
            tmp[i] = PipePattern(pos + i);
        wrap_ok = WritePipe(&w, tmp, n, TIMEOUT_POLL) == (int)n;
        pos += n;
        uint8_t got[300];
        wrap_ok = wrap_ok && ReadPipe(&r, got, n, TIMEOUT_POLL) == (int)n;
        for (size_t i = 0; wrap_ok && i < n; i++)
            wrap_ok = got[i] == PipePattern(rpos + i);
        rpos += n;
    }
    Check(wrap_ok, "200 odd-sized transfers wrap the ring without corruption");
    Check(pos > 3 * PIPE_TEST_SIZE, "and went around it several times");

    /* Full ring. */
    static uint8_t fill[PIPE_TEST_SIZE + 512];
    memset(fill, 0xAB, sizeof(fill));
    CheckEq(WritePipe(&w, fill, sizeof(fill), TIMEOUT_POLL), (int32_t)PIPE_TEST_SIZE,
            "a polled write stops when the ring is full");
    CheckEq((int32_t)GetPipeFree(&w), 0, "no room left");
    CheckEq(WritePipe(&w, fill, 1, TIMEOUT_POLL), ERR_TIMEOUT,
            "a polled write to a full ring -> TIMEOUT");
    CheckEq(WritePipe(&w, fill, 1, 30), ERR_TIMEOUT, "a timed write to a full ring -> TIMEOUT");
    CheckEq(TryWritePipe(&w, fill, 1), ERR_BUFFULL, "TryWriteAll on a full ring -> BUFFULL");
    CheckEq((int32_t)GetPipeDropped(&w), 1, "and the drop is counted");
    CheckEq(TryWritePipe(&w, fill, PIPE_TEST_SIZE + 1), ERR_OVERFLOW,
            "TryWriteAll bigger than the ring -> OVERFLOW");
    CheckEq(ReadPipe(&r, fill, 1000, TIMEOUT_POLL), 1000, "drain 1000");
    CheckEq(TryWritePipe(&w, fill, 1000), ZUZU_OK, "TryWriteAll fits again");
    CheckEq(TryWritePipe(&w, fill, 1001), ERR_BUFFULL, "TryWriteAll is all or nothing");
    CheckEq((int32_t)GetPipeDropped(&r), 2, "the reader sees the drop count too");
    CheckEq(ReadPipe(&r, fill, sizeof(fill), TIMEOUT_POLL), (int32_t)PIPE_TEST_SIZE,
            "drain the rest");

    /* EOF: the reader gets what was written, then 0. */
    CheckEq(WritePipe(&w, out, 50, TIMEOUT_POLL), 50, "write 50, then close the writer");
    ClosePipe(&w);
    Check(IsPipePeerClosed(&r), "the reader sees the writer gone");
    CheckEq(ReadPipe(&r, in, sizeof(in), TIMEOUT_POLL), 50, "buffered bytes survive the close");
    CheckEq(ReadPipe(&r, in, sizeof(in), TIMEOUT_POLL), 0, "then EOF");
    CheckEq(ReadPipe(&r, in, sizeof(in), TIMEOUT_INFINITE), 0, "EOF does not block");
    ClosePipe(&r);

    /* Broken pipe. */
    CreatePipe(PIPE_TEST_SIZE, &w, &r);
    ClosePipe(&r);
    Check(IsPipePeerClosed(&w), "the writer sees the reader gone");
    CheckEq(WritePipe(&w, out, 10, TIMEOUT_POLL), ERR_DEAD, "writing to a closed reader -> DEAD");
    CheckEq(TryWritePipe(&w, out, 10), ERR_DEAD, "TryWriteAll to a closed reader -> DEAD");
    ClosePipe(&w);
    CheckEq(WritePipe(&w, out, 1, TIMEOUT_POLL), ERR_BADARG, "a closed end is unusable");

    /* A producer thread pushes 64 KiB through a 4 KiB ring while we read. */
    CreatePipe(PIPE_TEST_SIZE, &w, &r);
    PipeJob job = {.end = &w, .total = 65536, .chunk = 300};
    Worker *pw = WorkerStart(PipeProducer, &job);
    size_t got_total = 0;
    bool stream_ok = true;
    uint8_t buf[500];
    for (;;) {
        int n = ReadPipe(&r, buf, sizeof(buf), 2000);
        if (n <= 0) {
            stream_ok = stream_ok && n == 0;
            break;
        }
        for (int i = 0; i < n; i++)
            stream_ok = stream_ok && buf[i] == PipePattern(got_total + (size_t)i);
        got_total += (size_t)n;
    }
    CheckEq(WorkerJoin(pw), 0, "the producer finishes");
    CheckEq((int32_t)got_total, 65536, "all 64 KiB arrive");
    Check(stream_ok, "in order, then EOF");
    ClosePipe(&r);

    /* A blocked reader wakes on data. */
    CreatePipe(PIPE_TEST_SIZE, &w, &r);
    PipeJob rj = {.end = &r};
    Worker *bw = WorkerStart(PipeBlockedReader, &rj);
    Sleep(30);
    WritePipe(&w, out, 5, TIMEOUT_POLL);
    CheckEq(WorkerJoin(bw), 5, "a blocked reader wakes when bytes arrive");

    /* A blocked reader wakes on EOF. */
    bw = WorkerStart(PipeBlockedReader, &rj);
    Sleep(30);
    ClosePipe(&w);
    CheckEq(WorkerJoin(bw), 0, "a blocked reader wakes with EOF when the writer closes");
    ClosePipe(&r);

    /* A blocked writer wakes when the reader closes. */
    CreatePipe(PIPE_TEST_SIZE, &w, &r);
    PipeJob wj = {.end = &w};
    bw = WorkerStart(PipeBlockedWriter, &wj);
    Sleep(50);
    CheckEq((int32_t)GetPipeFree(&w), 0, "the writer thread fills the ring and blocks");
    ClosePipe(&r);
    int32_t wres = WorkerJoin(bw);
    Check(wres == ERR_DEAD || wres <= -1000, "a blocked writer wakes when the reader closes");
    ClosePipe(&w);

    /* A blocked writer wakes when the reader makes room. */
    CreatePipe(PIPE_TEST_SIZE, &w, &r);
    memset(fill, 0, PIPE_TEST_SIZE);
    WritePipe(&w, fill, PIPE_TEST_SIZE, TIMEOUT_POLL);
    job = (PipeJob){.end = &w, .total = 100, .chunk = 100};
    Worker *rw = WorkerStart(PipeProducer, &job);
    Sleep(30);
    CheckEq(ReadPipe(&r, fill, 100, TIMEOUT_POLL), 100, "make room for a blocked writer");
    CheckEq(WorkerJoin(rw), 0, "it wakes and finishes");
    ClosePipe(&r);

    /* Handing an end on: duplicate the handles and open a second reader. */
    CreatePipe(PIPE_TEST_SIZE, &w, &r);
    Handle dm = -1, de = -1;
    CheckEq(DuplicatePipeHandles(&r, PERM_SEND | PERM_WAIT, &dm, &de), ZUZU_OK,
            "DuplicatePipeHandles");
    PipeEnd r2;
    CheckEq(OpenPipe(&r2, PIPE_READER, dm, de, 0, 1), ZUZU_OK, "OpenPipe on the duplicates");
    CheckEq((int32_t)r2.size, (int32_t)PIPE_TEST_SIZE, "it reads the ring size from the page");
    WritePipe(&w, out, 20, TIMEOUT_POLL);
    CheckEq(ReadPipe(&r2, in, sizeof(in), TIMEOUT_POLL), 20, "the second reader sees the bytes");
    Check(memcmp(in, out, 20) == 0, "intact");
    ClosePipe(&r2);
    ClosePipe(&r);
    ClosePipe(&w);

    PipeEnd bad;
    Handle small = CreateMem(1, 0);
    Handle ev = SysCreateEvent();
    CheckEq(OpenPipe(&bad, PIPE_READER, small, ev, 0, 1), ERR_BADARG, "OpenPipe on a header-only page -> BADARG");
    CheckEq(OpenPipe(&bad, PIPE_READER, -1, ev, 0, 1), ERR_BADARG, "OpenPipe(no memory) -> BADARG");
    CheckEq(OpenPipe(&bad, (PipeRole)0, small, ev, 0, 1), ERR_BADARG, "OpenPipe(bad role) -> BADARG");
    CheckEq(OpenPipe(&bad, PIPE_READER, small, ev, 3, 3), ERR_BADARG, "OpenPipe(same bit twice) -> BADARG");
    CheckEq(OpenPipe(&bad, PIPE_READER, small, ev, 31, 1), ERR_BADARG, "OpenPipe(bit 31) -> BADARG");
    SysCloseHandle(small);
    SysCloseHandle(ev);

    /* No leaks across create/use/close rounds. */
    for (int round = 0; round < 25; round++) {
        if (round == 3) {
            SleepAndSettle();
            g_section_pages = PagesFree();
        }
        PipeEnd lw, lr;
        CreatePipe(PIPE_SIZE_DEFAULT, &lw, &lr);
        WritePipe(&lw, out, 64, TIMEOUT_POLL);
        ReadPipe(&lr, in, 64, TIMEOUT_POLL);
        ClosePipe(&lw);
        ClosePipe(&lr);
    }
    SleepAndSettle();
    CheckEq((int32_t)PagesFree(), (int32_t)g_section_pages, "no free-page change after 22 pipe rounds");
}

/* logsvc: other services log through it too, so every check looks only at records tagged "zzlog". */
#define ZZ_TAG "zzlog"

/* What a reader of one source saw. */
typedef struct {
    int count;       /**< Records read. */
    int crash;       /**< Of them, stored through LOG_CRASH. */
    bool ordered;    /**< Sequence numbers strictly rose. */
    bool intact;     /**< Every message was whole and had the expected shape. */
    int first_n;     /**< Counter in the first "rec NNNN" message, or -1. */
    int last_n;      /**< Counter in the last one, or -1. */
    bool counted_up; /**< Counters rose by exactly one each time. */
    uint8_t min_seen;/**< Lowest level seen. */
} LogSeen;

static LogSeen LogReadAll(uint32_t from, uint8_t min_level, const char *src)
{
    LogSeen seen = {.ordered = true, .intact = true, .first_n = -1, .last_n = -1,
                    .counted_up = true, .min_seen = 0xFF};
    LogReader rd;
    LogReaderSpec spec = {.from_seq = from, .min_level = min_level, .source = src};
    if (OpenLogReader(&rd, &spec) != ZUZU_OK) {
        seen.intact = false;
        seen.count = -1;
        return seen;
    }
    uint32_t prev = 0;
    for (;;) {
        LogEntryHdr h;
        char msg[LOG_MSG_MAX + 1];
        int rc = ReadLogRecord(&rd, &h, msg, 3000);
        if (rc == 0)
            break;
        if (rc < 0) {
            seen.intact = false;
            break;
        }
        msg[h.length] = '\0';
        if (seen.count > 0 && !((int32_t)(prev - h.seq) < 0))
            seen.ordered = false;
        prev = h.seq;
        if (h.level < seen.min_seen)
            seen.min_seen = h.level;
        if (h.client == 255) {
            seen.crash++;
        } else if (strncmp(msg, "rec ", 4) == 0) {
            int n = atoi(msg + 4);
            if (seen.first_n < 0)
                seen.first_n = n;
            else if (n != seen.last_n + 1)
                seen.counted_up = false;
            seen.last_n = n;
        }
        seen.count++;
    }
    CloseLogReader(&rd);
    return seen;
}

static void TestLogsvc(void)
{
    BeginSection("logsvc");

    Handle port;
    Check(FindService(LOG_SERVICE, TIMEOUT_POLL, &port) == ZUZU_OK, "/svc/log is registered");
    if (port < 0)
        return;

    LogStatsReply st0;
    CheckEq(GetLogStats(&st0), ZUZU_OK, "LOG_STATS answers");

    CheckEq(CallService(port, &(uint32_t){99}, sizeof(uint32_t), NULL, 0), ERR_NOSYS,
            "an unknown command -> NOSYS");
    CheckEq(CallService(port, &(uint32_t){LOG_STATS}, 2, NULL, 0), ERR_BADARG,
            "a short request -> BADARG");
    CheckEq(CallService(port, &(uint32_t){SESSION_OPEN}, sizeof(uint32_t), NULL, 0), ERR_BADARG,
            "SESSION_OPEN without a port -> BADARG");

    /* The public port may only open sessions, claim and read stats. */
    CheckEq(CallService(port, &(uint32_t){SESSION_CLOSE}, sizeof(uint32_t), NULL, 0), ERR_NOTCONN,
            "SESSION_CLOSE on the public port -> NOTCONN");
    LogCrashRequest cr = {.op = LOG_CRASH, .level = LOG_LEVEL_ERROR};
    CheckEq(CallService(port, &cr, sizeof(cr), NULL, 0), ERR_NOSYS,
            "LOG_CRASH on the public port -> NOSYS");
    LogLevelRequest anysrc = {.op = LOG_SETLEVEL, .level = LOG_LEVEL_FATAL};
    CheckEq(CallService(port, &anysrc, sizeof(anysrc), NULL, 0), ERR_NOTCONN,
            "LOG_SETLEVEL on the public port -> NOTCONN");
    Handle admin = -1;
    CheckEq(ClaimLogAdmin(&admin), ERR_BUSY, "the admin port is already claimed (by rootsvc)");

    LogWriter c;
    CheckEq(OpenLogWriter(&c, ZZ_TAG), ZUZU_OK, "open a writer session");
    CheckEq(CallService(c.conn.port, &cr, sizeof(cr), NULL, 0), ERR_NOSYS,
            "LOG_CRASH on a session -> NOSYS");
    CheckEq(CallService(c.conn.port, &anysrc, sizeof(anysrc), NULL, 0), ERR_NOPERM,
            "an empty-source level on a session -> NOPERM");
    CheckEq(CallService(c.conn.port, &(uint32_t){SESSION_OPEN}, sizeof(uint32_t), NULL, 0),
            ERR_DUPLICATE, "SESSION_OPEN on a session -> DUPLICATE");

    /* Sessions are told apart by handle. */
    LogWriter a, b;
    CheckEq(OpenLogWriter(&a, "zza"), ZUZU_OK, "open session A");
    CheckEq(OpenLogWriter(&b, "zzb"), ZUZU_OK, "open session B");
    CheckEq(CallService(a.conn.port, &(uint32_t){SESSION_CLOSE}, sizeof(uint32_t), NULL, 0),
            ZUZU_OK, "end session A");
    CheckEq(CallService(a.conn.port, &(uint32_t){SESSION_CLOSE}, sizeof(uint32_t), NULL, 0),
            ERR_NOTCONN, "A's handle no longer works");
    CheckEq(PutLogRecord(&b, LOG_LEVEL_INFO, NULL, "rec b", 5), ZUZU_OK, "B is untouched");
    Sleep(50);
    LogSeen bseen = LogReadAll(0, 0, "zzb");
    CheckEq(bseen.count, 1, "and B's record was stored");
    CloseLogWriter(&a);
    CloseLogWriter(&b);

    /* Garbage in the pipe is thrown away and counted; later records still arrive. */
    uint8_t bad_level[16] = {9, 0, 3, 0};
    uint8_t bad_len[16] = {2, 0, 0xFF, 0xEA};
    uint8_t short_body[16] = {2, 0, 100, 0};
    CheckEq(TryWritePipe(&c.pipe, bad_level, sizeof(bad_level)), ZUZU_OK,
            "write a record with a bad level");
    Sleep(40);
    CheckEq(TryWritePipe(&c.pipe, bad_len, sizeof(bad_len)), ZUZU_OK,
            "write a record with a huge length");
    Sleep(40);
    CheckEq(TryWritePipe(&c.pipe, short_body, sizeof(short_body)), ZUZU_OK,
            "write a record cut short");
    Sleep(40);
    LogStatsReply st1;
    CheckEq(GetLogStats(&st1), ZUZU_OK, "stats after garbage");
    CheckEq((int32_t)(st1.malformed - st0.malformed), 3, "three malformed records counted");
    CheckEq(PutLogRecord(&c, LOG_LEVEL_INFO, NULL, "rec 0000", 8), ZUZU_OK,
            "a good record after garbage is accepted");

    /* A burst bigger than the pipe: whatever does not fit is dropped and counted, never blocks. */
    int burst_lost = 0;
    for (int i = 0; i < 6000; i++) {
        if (PutLogRecord(&c, LOG_LEVEL_TRACE, "zzburst", "burst", 5) != ZUZU_OK)
            burst_lost++;
    }
    Sleep(300);
    Check(burst_lost > 0, "a burst larger than the pipe loses some records");
    CheckEq((int32_t)GetPipeDropped(&c.pipe), burst_lost, "the pipe counted every drop");
    LogStatsReply st2;
    CheckEq(GetLogStats(&st2), ZUZU_OK, "stats after the burst");
    Check(st2.dropped >= (uint32_t)burst_lost, "logsvc reports the drops");

    /* Paced flood: no drops, and it wraps the 64 KiB history. */
    int lost = 0;
    for (int i = 1; i <= 8000; i++) {
        char m[32];
        int n = snprintf(m, sizeof(m), "rec %04d %s", i, (i % 3) ? "aa" : "bbbbbbbbb");
        if (PutLogRecord(&c, (i % 2000 == 0) ? LOG_LEVEL_ERROR : LOG_LEVEL_DEBUG, NULL, m,
                         (uint16_t)n) != ZUZU_OK)
            lost++;
        if (i % 400 == 0)
            Sleep(60);
    }
    Sleep(300);
    CheckEq(lost, 0, "a paced flood loses nothing");

    LogSeen all = LogReadAll(0, 0, ZZ_TAG);
    Check(all.intact && all.ordered, "the history comes back whole and in order");
    Check(all.counted_up, "no record is missing from the middle");
    CheckEq(all.last_n, 8000, "the newest record is the last one written");
    Check(all.first_n > 1, "the oldest records were evicted");
    Check(all.count > 500 && all.count < 8000, "the history holds a bounded number of records");

    LogSeen errs = LogReadAll(0, LOG_LEVEL_ERROR, ZZ_TAG);
    Check(errs.count > 0 && errs.min_seen >= LOG_LEVEL_ERROR && errs.intact,
          "a reader can ask for one level and up");

    LogStatsReply st3;
    CheckEq(GetLogStats(&st3), ZUZU_OK, "stats before reading past the end");
    LogSeen none = LogReadAll(st3.next_seq + 1000, 0, ZZ_TAG);
    CheckEq(none.count, 0, "reading from a sequence number past the end gives nothing");

    /* Follow mode delivers new records as they arrive. */
    LogReader rd;
    CheckEq(OpenLogReader(&rd, &(LogReaderSpec){.source = "zzfollow", .flags = LOG_READ_FOLLOW}),
            ZUZU_OK, "open a following reader");
    LogEntryHdr h;
    char msg[LOG_MSG_MAX];
    CheckEq(ReadLogRecord(&rd, &h, msg, 100), ERR_TIMEOUT,
            "a following reader waits when caught up");
    CheckEq(PutLogRecord(&c, LOG_LEVEL_WARN, "zzfollow", "rec live", 8), ZUZU_OK,
            "write a new record");
    CheckEq(ReadLogRecord(&rd, &h, msg, 1000), 1, "the following reader gets it");
    CheckEq(h.length, 8, "whole");
    Check(h.client != 255 && memcmp(h.source, "zzfollow", 8) == 0, "and the source tag is kept");
    CloseLogReader(&rd);

    /* Per-source level: a session may set its own source's, not another's. */
    LogWriter lv;
    CheckEq(OpenLogWriter(&lv, "zzlvl"), ZUZU_OK, "open a session for the level test");
    LogLevelRequest lvl = {.op = LOG_SETLEVEL, .level = LOG_LEVEL_ERROR};
    memcpy(lvl.source, "zzlog", 6);
    CheckEq(CallService(lv.conn.port, &lvl, sizeof(lvl), NULL, 0), ERR_NOPERM,
            "a session cannot set another source's level");
    memcpy(lvl.source, "zzlvl", 6);
    CheckEq(CallService(lv.conn.port, &lvl, sizeof(lvl), NULL, 0), ZUZU_OK, "it can set its own");
    PutLogRecord(&lv, LOG_LEVEL_INFO, NULL, "rec 1", 5);
    PutLogRecord(&lv, LOG_LEVEL_ERROR, NULL, "rec 2", 5);
    Sleep(50);
    LogSeen lvs = LogReadAll(0, 0, "zzlvl");
    CheckEq(lvs.count, 1, "records below a source's minimum are dropped");
    lvl.level = 0;
    CheckEq(CallService(lv.conn.port, &lvl, sizeof(lvl), NULL, 0), ZUZU_OK, "clear it again");
    lvl.level = 99;
    CheckEq(CallService(lv.conn.port, &lvl, sizeof(lvl), NULL, 0), ERR_BADARG,
            "a level out of range -> BADARG");
    CloseLogWriter(&lv);

    /* Idle sessions are kept. */
    enum { EXTRA = 20 };
    LogWriter extra[EXTRA];
    int made = 0, wrote = 0;
    for (int i = 0; i < EXTRA; i++)
        made += OpenLogWriter(&extra[i], "zzext") == ZUZU_OK;
    CheckEq(made, EXTRA, "open 20 more sessions");
    for (int i = 0; i < EXTRA; i++)
        wrote += PutLogRecord(&extra[i], LOG_LEVEL_INFO, NULL, "rec y", 5) == ZUZU_OK;
    CheckEq(wrote, EXTRA, "every one of them still works");
    for (int i = 0; i < EXTRA; i++)
        CloseLogWriter(&extra[i]);
    CheckEq(LogReadAll(0, 0, "zzext").count, EXTRA, "records written just before closing are kept");

    CloseLogWriter(&c);
    SysCloseHandle(port);
}

static void RunSuite(void)
{
    TestBitmap();
    TestBasics();
    TestHandles();
    TestMemory();
    TestLbx();
    TestEvents();
    TestEventMasks();
    TestIpc();
    TestObservers();
    TestTasks();
    TestPriorities();
    TestTcbPriority();
    TestSpaces();
    TestSuspend();
    TestWaiterResort();
    TestHold();
    TestOwnerDestroy();
    TestInjectObj();
    TestMsg();
    TestHardening();
    TestCallTimeout();
    TestMapPerms();
    TestBoundBits();
    TestRecursiveEvents();
    TestDma();
    TestKittens();
    TestTaskLifetime();
    TestManyThreads();
    TestStress();
    TestSecurity();
    TestSync();
    TestHeap();
    TestReadOnlyCopyOut();
    TestDmaAdoptRights();
    TestDmaMapRights();
    TestSpaceDestroyRights();
    TestUnansweredReceive();
    TestFaultObservers();
    TestFaultedCount();
    TestPipes();
    TestLogsvc();
    TestMemMgmtRebind();
    TestClosedEventObservers();
    TestReplyStrayTimeout();
    TestStaleTicketHandle();
    TestTimeSliceCap();
    TestLeaks();
}

int main(void)
{
    UserspaceDebugLog("zztest: Prowl syscall suite starting (%d passes)", PASSES);

    int pass_total = 0, fail_total = 0;
    uint32_t pages_at_pass_end[PASSES];
    for (int pass = 0; pass < PASSES; pass++) {
        g_cur = -1;
        g_verbose = (pass == 0); /* later passes only report failures */
        UserspaceDebugLog("zztest: ===== pass %d =====", pass + 1);
        RunSuite();
        EndSection();

        int pass_ok = 0, pass_fail = 0;
        for (int i = 0; i <= g_cur; i++) {
            if (pass == 0)
                UserspaceDebugLog("zztest: %-22s %3d pass %3d fail", g_sections[i].name,
                                  g_sections[i].pass, g_sections[i].fail);
            pass_ok += g_sections[i].pass;
            pass_fail += g_sections[i].fail;
        }
        UserspaceDebugLog("zztest: pass %d: %d pass %d fail", pass + 1, pass_ok, pass_fail);
        pass_total += pass_ok;
        fail_total += pass_fail;
        SleepAndSettle();
        pages_at_pass_end[pass] = PagesFree();
    }

    /* Pass 1 absorbs one-time kernel allocations; after that the suite as a
     * whole must not lose a single page. */
    int32_t drift = (int32_t)pages_at_pass_end[PASSES - 2] - (int32_t)pages_at_pass_end[PASSES - 1];
    UserspaceDebugLog("zztest: whole-suite page drift between the last two passes: %d", drift);
    if (drift != 0)
        fail_total++;

    UserspaceDebugLog("zztest: TOTAL %d pass %d fail -> %s", pass_total, fail_total,
                      fail_total ? "FAILED" : "ALL PASSED");
    return fail_total;
}
