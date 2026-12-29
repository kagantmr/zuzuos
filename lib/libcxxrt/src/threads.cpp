/**
 * @file
 * @brief The parts of std::thread, std::condition_variable, std::future and std::call_once that
 *        the toolchain leaves out.
 */

#include "per_thread.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <ztask/ztask.h>
#include <zuzu/zuzu.h>

/** @brief Stack of a std::thread, in bytes. Throwing and streams need more than ztask's default. */
#define THREAD_STACK (64 * 1024)

/** @brief Who frees a thread: whoever finds the other side already done. */
enum ThreadPhase { THREAD_RUNNING, THREAD_DETACHED, THREAD_FINISHED };

/** @brief A thread started by std::thread. */
struct CxxThread {
    void *state;            /**< What it runs. */
    void (*run)(void *);    /**< Runs and frees @c state. */
    ZTask *task;            /**< Its task. */
    std::atomic<int> phase; /**< A ThreadPhase. */
};

/** @brief First function of every std::thread. */
static void RunThread(void *arg)
{
    auto *t = static_cast<CxxThread *>(arg);
    *GetPerThread() = PerThread{nullptr, 0, nullptr, t};
    t->run(t->state);
    *GetPerThread() = PerThread{};
    if (t->phase.exchange(THREAD_FINISHED) == THREAD_DETACHED) {
        ZTask *task = t->task;
        delete t;
        SysCloseHandle(task->handle);
        task->detached = 1; /* the task frees its stack as it ends */
    }
}

/** @brief Waits for a thread to end and frees it. */
static void ReapThread(CxxThread *t)
{
    JoinZTask(t->task, TIMEOUT_INFINITE, nullptr);
    delete t;
}

namespace std
{

thread::_State::~_State() = default;

void thread::_M_start_thread(_State_ptr state, void (*)())
{
    PrepareForThreads();
    auto run = [](void *p) {
        _State_ptr s(static_cast<_State *>(p));
        s->_M_run();
    };
    auto *t = new CxxThread{state.get(), run, nullptr, THREAD_RUNNING};
    t->task = SpawnZTask(RunThread, t, THREAD_STACK);
    if (IsErrPtr(t->task)) {
        delete t;
        __throw_system_error(static_cast<int>(errc::resource_unavailable_try_again));
    }
    state.release();
    _M_id = id(t);
}

void thread::join()
{
    if (!joinable())
        __throw_system_error(static_cast<int>(errc::invalid_argument));
    if (_M_id == this_thread::get_id())
        __throw_system_error(static_cast<int>(errc::resource_deadlock_would_occur));
    ReapThread(_M_id._M_thread);
    _M_id = id();
}

void thread::detach()
{
    if (!joinable())
        __throw_system_error(static_cast<int>(errc::invalid_argument));
    CxxThread *t = _M_id._M_thread;
    if (t->phase.exchange(THREAD_DETACHED) == THREAD_FINISHED)
        ReapThread(t);
    _M_id = id();
}

unsigned thread::hardware_concurrency() noexcept { return 1; }

void this_thread::__sleep_for(chrono::seconds s, chrono::nanoseconds ns)
{
    int64_t ms = s.count() * 1000 + (ns.count() + 999999) / 1000000;
    for (; ms > INT32_MAX; ms -= INT32_MAX)
        Sleep(INT32_MAX);
    if (ms > 0)
        Sleep(static_cast<Duration>(ms));
}

condition_variable::condition_variable() noexcept = default;
condition_variable::~condition_variable() noexcept = default;
void condition_variable::notify_one() noexcept { _M_cond.notify_one(); }
void condition_variable::notify_all() noexcept { _M_cond.notify_all(); }
void condition_variable::wait(unique_lock<mutex> &lock) { _M_cond.wait(*lock.mutex()); }

__future_base::_Result_base::_Result_base() = default;
__future_base::_Result_base::~_Result_base() = default;

/* std::call_once() without thread-local storage passes its function through these. */
function<void()> __once_functor;
static unique_lock<mutex> *g_once_lock;

mutex &__get_once_mutex()
{
    static mutex once;
    return once;
}

void __set_once_functor_lock_ptr(unique_lock<mutex> *lock) { g_once_lock = lock; }

extern "C" void __once_proxy()
{
    function<void()> fn = std::move(__once_functor);
    if (unique_lock<mutex> *lock = g_once_lock) {
        g_once_lock = nullptr;
        lock->unlock();
    }
    fn();
}

} /* namespace std */
