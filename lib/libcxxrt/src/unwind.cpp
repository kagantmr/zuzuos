/**
 * @file
 * @brief Finding the unwind tables that exceptions use, and symbols libstdc++ expects.
 */

#include "per_thread.h"

#include <errno.h>
#include <sys/types.h>

extern "C" {

/** @brief Identifies this program to __cxa_atexit(). */
__attribute__((visibility("hidden"))) extern void *__dso_handle;
void *__dso_handle = nullptr;

/** @brief Changes a file's size; fsd cannot, so it fails. Used by std::filesystem::resize_file().
 */
int truncate(const char *, off_t)
{
    errno = ENOSYS;
    return -1;
}
}

#ifdef __aarch64__

extern "C" {
extern char __eh_frame_start[];
void __register_frame(void *frames);
void *_Unwind_Find_FDE(void *pc, void **bases);
}

/** @brief Tells the unwinder where the tables are. ARM finds its own by symbol. */
__attribute__((constructor(101))) static void RegisterFrames()
{
    __register_frame(__eh_frame_start);
}

void PrepareForThreads()
{
    /* The first lookup sorts the tables without a lock, so do it before there are threads. */
    static bool done;
    if (done)
        return;
    done = true;
    void *bases[3];
    _Unwind_Find_FDE(reinterpret_cast<void *>(&PrepareForThreads), bases);
}

#else

void PrepareForThreads() {}

#endif
