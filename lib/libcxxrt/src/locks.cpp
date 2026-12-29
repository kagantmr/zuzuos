/**
 * @file
 * @brief Locks and per-thread data under libstdc++, and the locks newlib takes.
 */

#include "per_thread.h"

#include <errno.h>
#include <sys/lock.h>
#include <sys/time.h>
#include <ztask/cv.h>
#include <zuzu/tls.h>
#include <zuzu/zuzu.h>

static_assert(sizeof(CondVariable) == sizeof(__gthread_cond_t));

static PerThread g_threads[MAX_TCB_PAGES * SLOTS_PER_PAGE];

PerThread *GetPerThread()
{
    /* The slots' pages are consecutive, so page modulo count is unique. */
    uintptr_t tcb = reinterpret_cast<uintptr_t>(GetTls());
    size_t page = (tcb / PAGE_SIZE) % MAX_TCB_PAGES;
    return &g_threads[page * SLOTS_PER_PAGE + (tcb % PAGE_SIZE) / TCB_SLOT_SIZE];
}

/** @brief Milliseconds until a time, rounded up; 0 if it has passed. */
static Duration GetTimeLeft(const timespec *until)
{
    timeval now;
    gettimeofday(&now, nullptr);
    int64_t us = (static_cast<int64_t>(until->tv_sec) - now.tv_sec) * 1000000 +
                 until->tv_nsec / 1000 - now.tv_usec;
    if (us <= 0)
        return 0;
    int64_t ms = (us + 999) / 1000;
    return ms < INT32_MAX ? static_cast<Duration>(ms) : INT32_MAX;
}

/** @brief Returns a lock's event, making it if this is its first use. */
static Handle GetLockEvent(__gthread_mutex_t *m)
{
    int event = __atomic_load_n(&m->event, __ATOMIC_ACQUIRE);
    if (event > 0)
        return event;
    Handle fresh = SysCreateEvent();
    if (fresh < 0)
        return fresh;
    int none = 0;
    if (__atomic_compare_exchange_n(&m->event, &none, fresh, false, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE))
        return fresh;
    SysCloseHandle(fresh);
    return none;
}

static bool TryLock(__gthread_mutex_t *m)
{
    int free = 0;
    if (!__atomic_compare_exchange_n(&m->state, &free, 1, false, __ATOMIC_ACQUIRE,
                                     __ATOMIC_RELAXED))
        return false;
    __atomic_store_n(&m->owner, static_cast<int>(GetTls()->tid), __ATOMIC_RELAXED);
    return true;
}

/** @brief Locks; @p until may be NULL to wait forever. */
static int Lock(__gthread_mutex_t *m, const timespec *until)
{
    if (TryLock(m))
        return 0;
    Handle event = GetLockEvent(m);
    while (__atomic_exchange_n(&m->state, 2, __ATOMIC_ACQUIRE) != 0) {
        Duration wait = until ? GetTimeLeft(until) : TIMEOUT_INFINITE;
        if (until && wait == 0)
            return ETIMEDOUT;
        if (event < 0)
            Sleep(1); /* out of handles: poll */
        else
            WaitOn(event, wait);
    }
    __atomic_store_n(&m->owner, static_cast<int>(GetTls()->tid), __ATOMIC_RELAXED);
    return 0;
}

static void Unlock(__gthread_mutex_t *m)
{
    __atomic_store_n(&m->owner, 0, __ATOMIC_RELAXED);
    if (__atomic_exchange_n(&m->state, 0, __ATOMIC_RELEASE) != 2)
        return;
    int event = __atomic_load_n(&m->event, __ATOMIC_ACQUIRE);
    if (event > 0)
        Signal(event, 1, false);
}

/** @brief Counts one more lock if the caller already holds it. */
static bool LockAgain(__gthread_mutex_t *m)
{
    if (__atomic_load_n(&m->owner, __ATOMIC_RELAXED) != static_cast<int>(GetTls()->tid))
        return false;
    m->depth++;
    return true;
}

/** @brief Waits on a condition variable; @p until may be NULL to wait forever. */
static int WaitCond(__gthread_cond_t *c, __gthread_mutex_t *m, const timespec *until)
{
    auto *cv = reinterpret_cast<CondVariable *>(c);
    int depth = m->depth;
    int rc = 0;
    uint32_t ticket = cv->seq.load();
    cv->waiters.fetch_add(1);
    m->depth = 0;
    Unlock(m);
    while (cv->seq.load() == ticket) {
        int posts = cv->sem.count.load();
        if (posts > 0) {
            cv->sem.count.compare_exchange_strong(posts, posts - 1);
            continue;
        }
        Duration wait = until ? GetTimeLeft(until) : TIMEOUT_INFINITE;
        if (until && wait == 0) {
            rc = ETIMEDOUT;
            break;
        }
        WaitOn(cv->sem.event, wait);
    }
    cv->waiters.fetch_sub(1);
    Lock(m, nullptr);
    m->depth = depth;
    return rc;
}

extern "C" {

__gthread_t __gthread_self()
{
    PerThread *mine = GetPerThread();
    return mine->self ? mine->self : reinterpret_cast<__gthread_t>(mine);
}

int __gthread_yield()
{
    Yield();
    return 0;
}

int __gthread_once(__gthread_once_t *once, void (*fn)())
{
    int seen = 0;
    while (
        !__atomic_compare_exchange_n(once, &seen, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) {
        if (seen == 2)
            return 0;
        seen = 0;
        Sleep(1);
    }
    try {
        fn();
    } catch (...) {
        __atomic_store_n(once, 0, __ATOMIC_RELEASE);
        throw;
    }
    __atomic_store_n(once, 2, __ATOMIC_RELEASE);
    return 0;
}

int __gthread_mutex_destroy(__gthread_mutex_t *m)
{
    if (m->event > 0)
        SysCloseHandle(m->event);
    m->event = 0;
    return 0;
}

int __gthread_mutex_lock(__gthread_mutex_t *m) { return Lock(m, nullptr); }

int __gthread_mutex_trylock(__gthread_mutex_t *m) { return TryLock(m) ? 0 : EBUSY; }

int __gthread_mutex_timedlock(__gthread_mutex_t *m, const __gthread_time_t *until)
{
    return Lock(m, until);
}

int __gthread_mutex_unlock(__gthread_mutex_t *m)
{
    Unlock(m);
    return 0;
}

int __gthread_recursive_mutex_destroy(__gthread_recursive_mutex_t *m)
{
    return __gthread_mutex_destroy(m);
}

int __gthread_recursive_mutex_lock(__gthread_recursive_mutex_t *m)
{
    return LockAgain(m) ? 0 : Lock(m, nullptr);
}

int __gthread_recursive_mutex_trylock(__gthread_recursive_mutex_t *m)
{
    return LockAgain(m) || TryLock(m) ? 0 : EBUSY;
}

int __gthread_recursive_mutex_timedlock(__gthread_recursive_mutex_t *m,
                                        const __gthread_time_t *until)
{
    return LockAgain(m) ? 0 : Lock(m, until);
}

int __gthread_recursive_mutex_unlock(__gthread_recursive_mutex_t *m)
{
    if (m->depth > 0)
        m->depth--;
    else
        Unlock(m);
    return 0;
}

void __gthread_cond_init_function(__gthread_cond_t *c)
{
    InitCondVar(reinterpret_cast<CondVariable *>(c));
}

int __gthread_cond_destroy(__gthread_cond_t *c)
{
    DestroyCondVar(reinterpret_cast<CondVariable *>(c));
    return 0;
}

int __gthread_cond_signal(__gthread_cond_t *c)
{
    SignalCondVar(reinterpret_cast<CondVariable *>(c));
    return 0;
}

int __gthread_cond_broadcast(__gthread_cond_t *c)
{
    BroadcastCondVar(reinterpret_cast<CondVariable *>(c));
    return 0;
}

int __gthread_cond_wait(__gthread_cond_t *c, __gthread_mutex_t *m)
{
    return WaitCond(c, m, nullptr);
}

int __gthread_cond_wait_recursive(__gthread_cond_t *c, __gthread_recursive_mutex_t *m)
{
    return WaitCond(c, m, nullptr);
}

int __gthread_cond_timedwait(__gthread_cond_t *c, __gthread_mutex_t *m,
                             const __gthread_time_t *until)
{
    return WaitCond(c, m, until);
}

/** @brief The calling thread's exception state; libsupc++'s own is shared by all threads. */
void *__cxa_get_globals() { return GetPerThread(); }

/** @brief As __cxa_get_globals(). */
void *__cxa_get_globals_fast() { return GetPerThread(); }

/** @brief newlib's lock type. newlib only passes pointers to it around. */
struct __lock {
    __gthread_recursive_mutex_t mutex; /**< The lock. */
};

struct __lock __lock___sfp_recursive_mutex;    /**< newlib's list of open files. */
struct __lock __lock___atexit_recursive_mutex; /**< newlib's atexit() list. */
struct __lock __lock___at_quick_exit_mutex;    /**< newlib's at_quick_exit() list. */
struct __lock __lock___malloc_recursive_mutex; /**< newlib's heap. */
struct __lock __lock___env_recursive_mutex;    /**< newlib's environment. */
struct __lock __lock___tz_mutex;               /**< newlib's time zone. */
struct __lock __lock___dd_hash_mutex;          /**< newlib's directory table. */
struct __lock __lock___arc4random_mutex;       /**< newlib's random numbers. */

/** @brief Makes a lock for newlib. */
void __retarget_lock_init_recursive(_LOCK_T *lock) { *lock = new __lock{}; }
/** @brief As __retarget_lock_init_recursive(). */
void __retarget_lock_init(_LOCK_T *lock) { *lock = new __lock{}; }
/** @brief Frees a lock from __retarget_lock_init(). */
void __retarget_lock_close_recursive(_LOCK_T lock)
{
    __gthread_mutex_destroy(&lock->mutex);
    delete lock;
}
/** @brief As __retarget_lock_close_recursive(). */
void __retarget_lock_close(_LOCK_T lock) { __retarget_lock_close_recursive(lock); }
/** @brief Locks for newlib. */
void __retarget_lock_acquire_recursive(_LOCK_T lock)
{
    __gthread_recursive_mutex_lock(&lock->mutex);
}
/** @brief Locks for newlib. */
void __retarget_lock_acquire(_LOCK_T lock) { __gthread_mutex_lock(&lock->mutex); }
/** @brief Tries to lock for newlib; returns nonzero if it did. */
int __retarget_lock_try_acquire_recursive(_LOCK_T lock)
{
    return __gthread_recursive_mutex_trylock(&lock->mutex) == 0;
}
/** @brief As __retarget_lock_try_acquire_recursive(). */
int __retarget_lock_try_acquire(_LOCK_T lock) { return TryLock(&lock->mutex); }
/** @brief Unlocks for newlib. */
void __retarget_lock_release_recursive(_LOCK_T lock)
{
    __gthread_recursive_mutex_unlock(&lock->mutex);
}
/** @brief Unlocks for newlib. */
void __retarget_lock_release(_LOCK_T lock) { Unlock(&lock->mutex); }

} /* extern "C" */
