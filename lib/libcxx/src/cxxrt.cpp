/**
 * @file
 * @brief The C++ runtime for zlibc programs
 */

#include <stddef.h>
#include <stdlib.h>
#include <zuzu/zuzu.h>

/** @brief Allocates memory for new; quits the program if there is none. */
void *operator new(size_t size)
{
    void *p = malloc(size ? size : 1);
    if (!p)
        Quit(ERR_NOMEM);
    return p;
}

/** @brief Allocates memory for new[]. */
void *operator new[](size_t size) { return operator new(size); }

/** @brief Frees memory from new. */
void operator delete(void *p) noexcept { free(p); }

/** @brief Frees memory from new[]. */
void operator delete[](void *p) noexcept { free(p); }

/** @brief Frees memory from new, when the compiler knows the size. */
void operator delete(void *p, size_t) noexcept { free(p); }

/** @brief Frees memory from new[], when the compiler knows the size. */
void operator delete[](void *p, size_t) noexcept { free(p); }

/** @brief Stands in for a pure virtual function; reaching it is a bug. */
extern "C" [[noreturn]] void __cxa_pure_virtual()
{
    Quit(ERR_NOSYS);
    for (;;) {
    }
}

/** @brief Accepts the destructor of a static local, which never runs. */
extern "C" int atexit(void (*)()) { return 0; }