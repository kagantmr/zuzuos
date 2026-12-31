/**
 * @file
 * @brief Implementation of tasks used as threads.
 */

#include <ztask/ztask.h>
#include <zuzu/err.h>
#include <zuzu/zuzu.h>

/**
 * @brief First code every ZTask runs: calls the entry function, then ends the task.
 *
 * StartTask() starts a task in ARM mode, so on ARM this cannot be Thumb code.
 *
 * @param[in] t The task's control block, passed in r0.
 */
#ifdef __arm__
__attribute__((target("arm")))
#endif
static void ZTaskTrampoline(ZTask *t)
{
    t->entry(t->arg);
    if (t->detached)
        ArchUnmapAndQuit(t->base);
    Quit(ZUZU_OK);
}

/**
 * @brief Maps a stack, places the control block on it and starts the task.
 *
 * @param[in] entry      Function the task runs.
 * @param[in] arg        Argument passed to @p entry.
 * @param[in] stack_size Stack size in bytes, or 0 for the default.
 * @param[in] detached   Non-zero if the task frees its own stack.
 * @return The task, or an error code encoded as a pointer.
 */
static ZTask *Spawn(void (*entry)(void *), void *arg, size_t stack_size, int detached)
{
    if (stack_size == 0)
        stack_size = ZTASK_DEFAULT_STACK;
    if (stack_size < (2 * sizeof(ZTask)) + 256)
        return (ZTask *)(intptr_t)ERR_BADARG;

    char *base = MapAnonMem(stack_size, 0, PROT_READ | PROT_WRITE);
    if (IsErrPtr(base))
        return (ZTask *)base;

    VirtAddr top = ((VirtAddr)base + stack_size - sizeof(ZTask)) & ~(VirtAddr)7;
    ZTask *t = (ZTask *)top;
    t->base = base;
    t->size = stack_size;
    t->entry = entry;
    t->arg = arg;
    t->detached = detached;

    t->handle = CreateTask(-1);
    if (t->handle < 0) {
        Err rc = t->handle;
        UnmapMem(base);
        return (ZTask *)(intptr_t)rc;
    }

    Err rc = StartTask(t->handle, ZTaskTrampoline, t, (uint32_t)(VirtAddr)t, 0);
    if (rc != ZUZU_OK) {
        SysCloseHandle(t->handle);
        UnmapMem(base);
        return (ZTask *)(intptr_t)rc;
    }
    return t;
}

ZTask *SpawnZTask(void (*entry)(void *), void *arg, size_t stack_size)
{
    return Spawn(entry, arg, stack_size, 0);
}

Err SpawnDetachedZTask(void (*entry)(void *), void *arg, size_t stack_size)
{
    Handle h;
    ZTask *t = Spawn(entry, arg, stack_size, 1);
    if (IsErrPtr(t))
        return (Err)(intptr_t)t;
    h = t->handle;
    SysCloseHandle(h);
    return ZUZU_OK;
}

Err JoinZTask(ZTask *t, Duration timeout, int32_t *exit_status)
{
    TaskWaitResult r = WaitOnTask(t->handle, timeout);
    if (r.status != ZUZU_OK)
        return r.status;

    if (exit_status)
        *exit_status = r.value;
    SysCloseHandle(t->handle);
    UnmapMem(t->base);
    return r.outcome == TASK_EXITED ? ZUZU_OK : ERR_DEAD;
}
