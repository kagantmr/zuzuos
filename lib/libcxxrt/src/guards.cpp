/**
 * @file
 * @brief Guards for static locals; libsupc++'s are not safe with threads.
 *
 * On its own because the compiler declares these itself, with another type on AArch64, in any
 * file that has a guarded static local, and library headers do.
 */

#include <cxxabi.h>
#include <zuzu/zuzu.h>

extern "C" {

/**
 * @brief Starts the initialisation of a static local.
 *
 * @param[in] g Its guard: byte 0 is set once it is done, byte 1 while it runs.
 * @return 1 if the caller must initialise it, 0 if it is done.
 */
int __cxa_guard_acquire(__cxxabiv1::__guard *g)
{
    char *guard = reinterpret_cast<char *>(g);
    for (;;) {
        if (__atomic_load_n(&guard[0], __ATOMIC_ACQUIRE))
            return 0;
        char idle = 0;
        if (__atomic_compare_exchange_n(&guard[1], &idle, 1, false, __ATOMIC_ACQUIRE,
                                        __ATOMIC_RELAXED)) {
            if (!__atomic_load_n(&guard[0], __ATOMIC_ACQUIRE))
                return 1;
            __atomic_store_n(&guard[1], 0, __ATOMIC_RELEASE);
            return 0;
        }
        Sleep(1);
    }
}

/** @brief Ends an initialisation that threw. */
void __cxa_guard_abort(__cxxabiv1::__guard *g)
{
    char *guard = reinterpret_cast<char *>(g);
    __atomic_store_n(&guard[1], 0, __ATOMIC_RELEASE);
}

/** @brief Ends an initialisation. */
void __cxa_guard_release(__cxxabiv1::__guard *g)
{
    char *guard = reinterpret_cast<char *>(g);
    __atomic_store_n(&guard[0], 1, __ATOMIC_RELEASE);
    __atomic_store_n(&guard[1], 0, __ATOMIC_RELEASE);
}

} /* extern "C" */
