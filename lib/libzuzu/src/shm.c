/**
 * @file
 * @brief Shared memory.
 */

#include <zuzu/shm.h>
#include <zuzu/zuzu.h>

/** @brief Page size memory objects are made of. */
#define PAGE_BYTES 4096u

Err ShmMap(Shm *shm, Handle mem, uint32_t prot)
{
    *shm = (Shm){.mem = HANDLE_NONE};
    size_t size = 0;
    TRY(HandleQuerySize(mem, &size));
    void *ptr = MemMap(mem, 0, (MemProt)prot);
    if (PtrIsErr(ptr))
        return (Err)(intptr_t)ptr;
    *shm = (Shm){.ptr = ptr, .size = size, .mem = mem};
    return ZUZU_OK;
}

Err ShmAlloc(Shm *shm, size_t size, uint32_t flags)
{
    *shm = (Shm){.mem = HANDLE_NONE};
    if (size == 0 || size > SIZE_MAX - PAGE_BYTES)
        return ERR_BADARG;
    Handle mem = CreateMem((size + PAGE_BYTES - 1u) / PAGE_BYTES, (CreateMemoryFlags)flags);
    if (mem < 0)
        return (Err)mem;
    Err rc = ShmMap(shm, mem, PROT_READ | PROT_WRITE);
    if (rc != ZUZU_OK)
        HandleClose(mem);
    return rc;
}

Err ShmCreate(Shm *shm, size_t size) { return ShmAlloc(shm, size, 0); }

void ShmFree(Shm *shm)
{
    if (shm->ptr) {
        MemUnmap(shm->ptr);
        HandleClose(shm->mem);
    }
    *shm = (Shm){.mem = HANDLE_NONE};
}
