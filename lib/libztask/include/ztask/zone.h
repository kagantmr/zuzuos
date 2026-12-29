/**
 * @file zone.h
 * @brief Critical zone synchronization utilities.
 */

#ifndef ZUZU_SYNC_ZONE_H
#define ZUZU_SYNC_ZONE_H

#include "zuzu/err.h"
#include <stdatomic.h>
#include <zuzu/handle.h>
#include <zuzu/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Struct describing a zone.
 */
typedef struct {
    Tid owner; /**< Current owner. 0 means no owner. */
    _Atomic(int) locked; /**< Atomic integer showing the zone is entered. */
    Handle event; /**< Event waiters block on, or HANDLE_NONE until the first one needs it. */
} Zone;

/**
 * @brief Initializer for a static Zone, which then needs no InitZone().
 *
 * The first task that has to wait creates the event, so an uncontended zone costs no handle.
 */
#define ZONE_INIT {0, 0, HANDLE_NONE}

/**
 * @brief Create a Zone.
 * 
 * @param[in] z Pointer to a zone object to initialize.
 * @return ZUZU_OK on success, negative error code if the Event object couldn't be created.
 */
Err InitZone(Zone *z);

/**
 * @brief Destroy a Zone.
 * 
 * @param[in] z Pointer to a zone object to destroy.
 * @return ZUZU_OK on success, negative error code if the Event object couldn't be destroyed.
 */
Err DestroyZone(Zone *z);

/**
 * @brief Try entering a Zone and block if it is occupied.
 * 
 * @param[in] z The zone to enter to.
 * @return ZUZU_OK on success.
 */
Err EnterZone(Zone *z);

/**
 * @brief Exit a Zone.
 * 
 * @param[in] z The zone to exit from.
 */
void ExitZone(Zone *z);

/**
 * @brief Try entering a Zone and return with an error if occupied.
 * 
 * @param[in] z The zone to enter to.
 * @return ZUZU_OK on success, ERR_BUSY if the zone is occupied.
 */
Err TryEnterZone(Zone *z);

/** 
 * @brief Helper for IN_ZONE macro.
 * 
 * @param[in] zp Pointer to a pointer to a zone.
 */
static inline void _ZoneCleanup(Zone **zp)
{
    if (*zp)
        ExitZone(*zp);
}

/**
 * @brief Zone enter and exit wrapper.
 */
#define IN_ZONE(zptr)                                                                              \
    for (Zone * _zone_guard __attribute__((cleanup(_ZoneCleanup))) = (EnterZone(zptr), (zptr)),    \
                            *_zone_once = _zone_guard;                                             \
         _zone_once; _zone_once = NULL)

#ifdef __cplusplus
}
#endif

#endif /* ZUZU_SYNC_ZONE_H */
