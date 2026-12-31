/**
 * @file
 * @brief Shared inside libmsg.
 */

#ifndef MSG_INTERNAL_H
#define MSG_INTERNAL_H

#include <msg/session.h>

/**
 * @brief Replies to a call, moving a handle to the caller.
 *
 * @param[in]     r    The call.
 * @param[in]     rep  Reply.
 * @param[in]     len  Its length in bytes.
 * @param[in,out] move Handle to send, dropped here afterwards; NULL for none.
 * @return ZUZU_OK, or an error code.
 */
Err ReplyMove(Request *r, const void *rep, uint32_t len, Handle *move);

/**
 * @brief Reserves the loop bits a server's sessions need.
 *
 * @param[in] server Server.
 * @return ZUZU_OK, or an error code.
 */
Err SessionsInit(Server *server);

/**
 * @brief Finds the session a call came from.
 *
 * @param[in] server Server.
 * @param[in] id     Marker on the caller's handle.
 * @return The session, or NULL.
 */
Session *SessionFind(Server *server, Marker id);

/**
 * @brief Handles a SESSION_* op.
 *
 * @param[in] r   The call.
 * @param[in] s   The caller's session, or NULL on the public port.
 * @param[in] msg The request.
 * @return As an OpFn.
 */
Err SessionServe(Request *r, Session *s, const void *msg);

#endif /* MSG_INTERNAL_H */
