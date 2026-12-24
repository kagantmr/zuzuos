/**
 * @file
 * @brief Shared memory: a memory object and its mapping, kept together.
 */

#ifndef ZUZU_SHM_H
#define ZUZU_SHM_H

#include <stddef.h>
#include <stdint.h>
#include <zuzu/handle.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A mapped memory object. A zeroed Shm is empty. */
typedef struct {
    void *ptr;   /**< The mapping, or NULL when empty. */
    size_t size; /**< Bytes mapped, a whole number of pages. */
    Handle mem;  /**< The memory object. */
} Shm;

/**
 * @brief Creates zeroed memory and maps it read-write.
 *
 * @param[out] shm  Receives the memory.
 * @param[in]  size Bytes wanted, rounded up to whole pages.
 * @return ZUZU_OK, or an error code; @p shm is empty on failure.
 */
Err CreateSharedMemory(Shm *shm, size_t size);

/**
 * @brief CreateSharedMemory() with memory flags.
 *
 * @param[out] shm   Receives the memory.
 * @param[in]  size  Bytes wanted, rounded up to whole pages.
 * @param[in]  flags MEM_* bits.
 * @return ZUZU_OK, or an error code.
 */
Err AllocSharedMemory(Shm *shm, size_t size, uint32_t flags);

/**
 * @brief Maps a memory object received from another program.
 *
 * @param[out] shm  Receives the memory, which owns @p mem from then on.
 * @param[in]  mem  Memory object; still the caller's on failure.
 * @param[in]  prot PROT_* bits.
 * @return ZUZU_OK, or an error code; @p shm is empty on failure.
 */
Err MapSharedMemory(Shm *shm, Handle mem, uint32_t prot);

/**
 * @brief Unmaps the memory and closes its handle. Safe on an empty Shm.
 *
 * @param[in,out] shm Memory to free; empty afterwards.
 */
void FreeSharedMemory(Shm *shm);

#ifdef __cplusplus
}
#endif

#endif /* ZUZU_SHM_H */
