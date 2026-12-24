/**
 * @file
 * @brief Threads for libstdc++
 */

#ifndef CXX_GTHR_DEFAULT_H
#define CXX_GTHR_DEFAULT_H

#include <time.h>

/** @brief Threads are available. */
#define __GTHREADS 1
/** @brief The parts C++11 needs are available. */
#define __GTHREADS_CXX0X 1
/** @brief Condition variables are available. */
#define __GTHREAD_HAS_COND 1

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A thread, or an address unique to a thread that std::thread did not start. */
typedef struct CxxThread *__gthread_t;
/** @brief Thread-specific data key; not supported. */
typedef int __gthread_key_t;
/** @brief One-time initialisation: 0 not run, 1 running, 2 done. */
typedef int __gthread_once_t;
/** @brief A point in real time. */
typedef struct timespec __gthread_time_t;

/** @brief A lock. All zero is unlocked. */
typedef struct {
    int state; /**< 0 free, 1 held, 2 held and someone may be waiting. */
    int owner; /**< Holder's thread ID. */
    int depth; /**< Times a recursive holder has locked it. */
    int event; /**< Event to wait on, made on first use, or 0. */
} __gthread_mutex_t;
/** @brief A lock its holder may take again. */
typedef __gthread_mutex_t __gthread_recursive_mutex_t;

/** @brief Storage for ztask's CondVariable. */
typedef struct {
    int raw[4]; /**< The CondVariable. */
} __gthread_cond_t;

/** @brief Initial value of a __gthread_once_t. */
#define __GTHREAD_ONCE_INIT 0
/** @brief Function that sets up a lock. */
#define __GTHREAD_MUTEX_INIT_FUNCTION __gthread_mutex_init_function
/** @brief Function that sets up a recursive lock. */
#define __GTHREAD_RECURSIVE_MUTEX_INIT_FUNCTION __gthread_mutex_init_function
/** @brief Function that sets up a condition variable. */
#define __GTHREAD_COND_INIT_FUNCTION __gthread_cond_init_function

/** @brief Sets up a lock. */
static inline void __gthread_mutex_init_function(__gthread_mutex_t *m)
{
    m->state = m->owner = m->depth = m->event = 0;
}

/** @brief Tells libstdc++ to lock, always. */
static inline int __gthread_active_p(void) { return 1; }

/** @brief Compares two threads. */
static inline int __gthread_equal(__gthread_t a, __gthread_t b) { return a == b; }

/** @brief Returns the calling thread. */
__gthread_t __gthread_self(void);
/** @brief Lets another thread run. */
int __gthread_yield(void);
/** @brief Runs @p fn unless it has already completed for @p once. */
int __gthread_once(__gthread_once_t *once, void (*fn)(void));

/** @brief Frees what a lock holds. */
int __gthread_mutex_destroy(__gthread_mutex_t *m);
/** @brief Locks, waiting as long as it takes. */
int __gthread_mutex_lock(__gthread_mutex_t *m);
/** @brief Locks, or returns EBUSY. */
int __gthread_mutex_trylock(__gthread_mutex_t *m);
/** @brief Locks, or returns ETIMEDOUT once @p until has passed. */
int __gthread_mutex_timedlock(__gthread_mutex_t *m, const __gthread_time_t *until);
/** @brief Unlocks. */
int __gthread_mutex_unlock(__gthread_mutex_t *m);

/** @brief As __gthread_mutex_destroy(). */
int __gthread_recursive_mutex_destroy(__gthread_recursive_mutex_t *m);
/** @brief As __gthread_mutex_lock(); the holder may lock again. */
int __gthread_recursive_mutex_lock(__gthread_recursive_mutex_t *m);
/** @brief As __gthread_mutex_trylock(); the holder may lock again. */
int __gthread_recursive_mutex_trylock(__gthread_recursive_mutex_t *m);
/** @brief As __gthread_mutex_timedlock(); the holder may lock again. */
int __gthread_recursive_mutex_timedlock(__gthread_recursive_mutex_t *m,
                                        const __gthread_time_t *until);
/** @brief Undoes one lock; the last one unlocks. */
int __gthread_recursive_mutex_unlock(__gthread_recursive_mutex_t *m);

/** @brief Sets up a condition variable. */
void __gthread_cond_init_function(__gthread_cond_t *c);
/** @brief Frees what a condition variable holds. */
int __gthread_cond_destroy(__gthread_cond_t *c);
/** @brief Wakes one waiter. */
int __gthread_cond_signal(__gthread_cond_t *c);
/** @brief Wakes every waiter. */
int __gthread_cond_broadcast(__gthread_cond_t *c);
/** @brief Unlocks, waits for a wake-up and locks again. */
int __gthread_cond_wait(__gthread_cond_t *c, __gthread_mutex_t *m);
/** @brief As __gthread_cond_wait(), for a recursive lock. */
int __gthread_cond_wait_recursive(__gthread_cond_t *c, __gthread_recursive_mutex_t *m);
/** @brief As __gthread_cond_wait(), or returns ETIMEDOUT once @p until has passed. */
int __gthread_cond_timedwait(__gthread_cond_t *c, __gthread_mutex_t *m,
                             const __gthread_time_t *until);

#ifdef __cplusplus
}
#endif

#endif /* CXX_GTHR_DEFAULT_H */
