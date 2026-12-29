/**
 * @file
 * @brief Handles and errors: the basics the service libraries build on.
 */

#ifndef ZUZU_HANDLE_H
#define ZUZU_HANDLE_H

#include <zuzu/err.h>
#include <zuzu/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Returns from the current function with @p expr's error, unless it is ZUZU_OK. */
#define TRY(expr)                                                                                  \
    do {                                                                                           \
        Err try_rc = (expr);                                                                       \
        if (try_rc != ZUZU_OK)                                                                     \
            return try_rc;                                                                         \
    } while (0)

/** @brief The value of a handle variable that holds nothing. */
#define HANDLE_NONE (-1)

/**
 * @brief Creates a port.
 *
 * @param[out] out Receives the port.
 * @return ZUZU_OK, or an error code.
 */
Err CreatePort(Handle *out);

/**
 * @brief Creates an event.
 *
 * @param[out] out Receives the event.
 * @return ZUZU_OK, or an error code.
 */
Err CreateEvent(Handle *out);

/**
 * @brief Makes a copy of a handle that can be sent to another program.
 *
 * @param[in]  h     Handle to copy.
 * @param[in]  perms PERM_* bits for the copy; PERM_TXFR is added.
 * @param[out] out   Receives the copy, for the caller to drop.
 * @return ZUZU_OK, or an error code.
 */
Err CopyHandle(Handle h, uint32_t perms, Handle *out);

/**
 * @brief Closes a handle and sets it to HANDLE_NONE; does nothing if it already is.
 *
 * @param[in,out] h Handle to close.
 */
void CloseHandle(Handle *h);

#ifdef __cplusplus
}
#endif

#endif /* ZUZU_HANDLE_H */
