/**
 * @file cv.c
 * @brief Implementation of condition variables.
 */

#include <stdatomic.h>
#include <ztask/cv.h>
#include <ztask/sem.h>
#include <ztask/zone.h>

Err InitCondVar(CondVariable *cv)
{
    atomic_store(&cv->seq, 0);
    atomic_store(&cv->waiters, 0);
    return InitSem(&cv->sem, 0);
}

Err DestroyCondVar(CondVariable *cv) { return DestroySem(&cv->sem); }

Err WaitCondVar(CondVariable *cv, Zone *z)
{
    uint32_t ticket = atomic_load(&cv->seq);
    atomic_fetch_add(&cv->waiters, 1);
    ExitZone(z);
    while (atomic_load(&cv->seq) == ticket)
        WaitSem(&cv->sem);
    atomic_fetch_sub(&cv->waiters, 1);
    EnterZone(z);
    return ZUZU_OK;
}

Err SignalCondVar(CondVariable *cv)
{
    atomic_fetch_add(&cv->seq, 1);
    if (atomic_load(&cv->waiters) > 0)
        PostSem(&cv->sem);
    return ZUZU_OK;
}

Err BroadcastCondVar(CondVariable *cv)
{
    atomic_fetch_add(&cv->seq, 1);
    int n = atomic_load(&cv->waiters);
    for (int i = 0; i < n; i++)
        PostSem(&cv->sem);
    return ZUZU_OK;
}
