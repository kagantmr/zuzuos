/**
 * @file
 * @brief Shared memory.
 */

#include <zuzu/shm.h>
#include <zuzu/zuzu.h>

/** @brief Page size memory objects are made of. */
#define PAGE_BYTES 4096u

Err MapSharedMemory(Shm *shm, Handle mem, uint32_t prot)
{
    *shm = (Shm){.mem = HANDLE_NONE};
    size_t size = 0;
    TRY(QueryHandleSize(mem, &size));
    void *ptr = MapMem(mem, 0, (MemProt)prot);
    if (IsErrPtr(ptr))
        return (Err)(intptr_t)ptr;
    *shm = (Shm){.ptr = ptr, .size = size, .mem = mem};
    return ZUZU_OK;
}

Err AllocSharedMemory(Shm *shm, size_t size, uint32_t flags)
{
    *shm = (Shm){.mem = HANDLE_NONE};
    if (size == 0 || size > SIZE_MAX - PAGE_BYTES)
        return ERR_BADARG;
    Handle mem = CreateMem((size + PAGE_BYTES - 1u) / PAGE_BYTES, (CreateMemoryFlags)flags);
    if (mem < 0)
        return (Err)mem;
    Err rc = MapSharedMemory(shm, mem, PROT_READ | PROT_WRITE);
    if (rc != ZUZU_OK)
        SysCloseHandle(mem);
    return rc;
}

Err CreateSharedMemory(Shm *shm, size_t size) { return AllocSharedMemory(shm, size, 0); }

void FreeSharedMemory(Shm *shm)
{
    if (shm->ptr) {
        UnmapMem(shm->ptr);
        SysCloseHandle(shm->mem);
    }
    *shm = (Shm){.mem = HANDLE_NONE};
}
