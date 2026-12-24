/**
 * @file
 * @brief Handle basics.
 */

#include <zuzu/handle.h>
#include <zuzu/zuzu.h>

/**
 * @brief Splits a "handle or error" result.
 *
 * @param[in]  h   Result of a Create call.
 * @param[out] out Receives the handle, or HANDLE_NONE.
 * @return ZUZU_OK, or the error.
 */
static Err Take(Handle h, Handle *out)
{
    *out = h >= 0 ? h : HANDLE_NONE;
    return h >= 0 ? ZUZU_OK : (Err)h;
}

Err PortNew(Handle *out) { return Take(CreatePort(), out); }

Err EventNew(Handle *out) { return Take(CreateEvent(), out); }

Err HandleCopy(Handle h, uint32_t perms, Handle *out)
{
    *out = HANDLE_NONE;
    return HandleDup(h, (HandlePerms)(perms | PERM_TXFR), MARKER_NONE, out);
}

void HandleDrop(Handle *h)
{
    if (*h >= 0)
        HandleClose(*h);
    *h = HANDLE_NONE;
}
