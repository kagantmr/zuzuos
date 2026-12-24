/**
 * @file session.h
 *
 * @brief Handlers for the SOCK_* ops. Each program has one session, which owns its sockets.
 */

#ifndef NETD_SESSION_H
#define NETD_SESSION_H

#include <list.h>
#include <msg/session.h>
#include <proto/socket.h>

/** @brief Most programs using sockets at once. */
#define SESSION_MAX 64
/** @brief Most sockets one program can hold. */
#define SESSION_SOCKETS_MAX 64

/** @brief What netd keeps in Session.state. */
typedef struct {
    ListHead sockets;  /**< The program's sockets. */
    uint32_t nsockets; /**< How many there are. */
} SessionSockets;

/** @brief The sockets of session @p s. */
static inline SessionSockets *SocketsOf(const Session *s) { return s->state; }

/** @brief How sessions of programs work. */
extern const SessionClass session_class;

/** @brief SOCK_OPEN. */
Err OpSockOpen(Request *r, const void *msg);
/** @brief SOCK_BIND. */
Err OpSockBind(Request *r, const void *msg);
/** @brief SOCK_LISTEN. */
Err OpSockListen(Request *r, const void *msg);
/** @brief SOCK_CONNECT. */
Err OpSockConnect(Request *r, const void *msg);
/** @brief SOCK_ACCEPT. */
Err OpSockAccept(Request *r, const void *msg);
/** @brief SOCK_SETOPT. */
Err OpSockSetOpt(Request *r, const void *msg);
/** @brief SOCK_CLOSE. */
Err OpSockClose(Request *r, const void *msg);

#endif /* NETD_SESSION_H */
