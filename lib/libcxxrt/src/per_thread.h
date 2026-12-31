/**
 * @file
 * @brief What the C++ runtime keeps for each thread.
 */

#ifndef CXX_PER_THREAD_H
#define CXX_PER_THREAD_H

#include <bits/gthr.h>

/**
 * @brief One thread's data. Starts with the __cxa_eh_globals of the C++ ABI.
 */
struct PerThread {
    void *caught;      /**< Exceptions being handled. */
    unsigned uncaught; /**< Exceptions in flight. */
    void *propagating; /**< Exception passing through cleanups; ARM only. */
    __gthread_t self;  /**< The thread, or NULL if std::thread did not start it. */
};

/** @brief Returns the calling thread's data. */
PerThread *GetPerThread();

/** @brief Gets exceptions ready for a second thread. Call before starting one. */
void PrepareForThreads();

#endif /* CXX_PER_THREAD_H */
