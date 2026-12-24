/**
 * @file
 * @brief Sockets: TCP and UDP through netd, over shared-memory rings.
 *
 * The first OpenSocket() opens this program's session with netd. Data goes through memory shared
 * with netd, never through messages; see proto/socket.h.
 *
 * Socket numbers are small integers local to the program, not handles. Addresses are in network
 * byte order, ports in host byte order. Sockets are for one thread, except that a second one may
 * receive while the first sends.
 */

#ifndef NET_SOCKET_H
#define NET_SOCKET_H

#include <net/nettypes.h>
#include <proto/net.h>
#include <proto/socket.h>
#include <zuzu/handle.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Picks the netd to use; call before the first OpenSocket().
 *
 * @param[in] service Service name; the default is NET_SERVICE. Must stay valid.
 */
void SetSocketService(const char *service);

/**
 * @brief Opens a socket.
 *
 * @param[in]  kind SOCK_KIND_TCP or SOCK_KIND_UDP.
 * @param[out] sock Receives the socket number, or -1 on failure.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_NOENT netd is not running.
 * @retval ERR_NOMEM Out of memory or handles.
 */
Err OpenSocket(SockType kind, int *sock);

/**
 * @brief Binds a socket to a local port.
 *
 * @param[in] sock Socket number.
 * @param[in] port Local port, or 0 for an ephemeral one.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_BADARG @p sock is not an open socket.
 */
Err BindSocket(int sock, uint16_t port);

/**
 * @brief Sets a socket option.
 *
 * @param[in] sock  Socket number.
 * @param[in] opt   A SockOpt.
 * @param[in] value The option's value.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_BADARG  @p sock is not an open socket, or @p opt is unknown.
 * @retval ERR_BADTYPE The socket is not UDP.
 * @retval ERR_NOENT   No usable interface has that ifindex.
 */
Err SetSocketOption(int sock, uint32_t opt, uint32_t value);

/**
 * @brief Queues one UDP datagram and rings netd. Does not block.
 *
 * @param[in] sock Socket number.
 * @param[in] ip   Destination address.
 * @param[in] port Destination port.
 * @param[in] buf  Payload.
 * @param[in] len  Payload length, at most SOCK_DGRAM_LIMIT.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_BADARG   @p sock is not an open socket.
 * @retval ERR_OVERFLOW @p len is larger than SOCK_DGRAM_LIMIT.
 * @retval ERR_NOTCONN  The socket is closed.
 * @retval ERR_BUFFULL  The tx ring has no room; try again later.
 */
Err SendSocketTo(int sock, uint32_t ip, uint16_t port, const void *buf, uint16_t len);

/**
 * @brief Receives one UDP datagram.
 *
 * A datagram longer than @p cap is truncated and the rest discarded. While
 * nothing has arrived it waits for socket activity; each wait may last up to
 * @p timeout.
 *
 * @param[in]  sock    Socket number.
 * @param[out] buf     Payload.
 * @param[in]  cap     Size of @p buf.
 * @param[out] len     Receives the bytes written to @p buf.
 * @param[out] ip      Sender address; may be NULL.
 * @param[out] port    Sender port; may be NULL.
 * @param[in]  timeout Milliseconds, TIMEOUT_POLL or TIMEOUT_INFINITE.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_BADARG    @p sock is not an open socket.
 * @retval ERR_NOTCONN   The socket is closed.
 * @retval ERR_TIMEOUT   Nothing arrived in time.
 * @retval ERR_MALFORMED The rx ring was corrupt; it has been emptied.
 */
Err RecvSocketFrom(int sock, void *buf, uint32_t cap, uint32_t *len, uint32_t *ip, uint16_t *port,
                   Duration timeout);

/**
 * @brief Closes a socket and releases its shared memory, even if netd reports an error.
 *
 * @param[in] sock Socket number.
 * @return netd's answer to the close.
 * @retval ERR_BADARG @p sock is not an open socket.
 */
Err CloseSocket(int sock);

/**
 * @brief Connects a TCP socket and waits until it is established or fails.
 *
 * @param[in] sock    Socket number.
 * @param[in] ip      Peer address.
 * @param[in] port    Peer port.
 * @param[in] timeout Limit on each wait for progress: milliseconds, TIMEOUT_POLL or
 *                    TIMEOUT_INFINITE.
 * @return ZUZU_OK once established, or an error code.
 * @retval ERR_BADARG  @p sock is not an open socket.
 * @retval ERR_TIMEOUT Still connecting.
 * @retval ERR_NOTCONN The connection failed without a more specific error.
 */
Err ConnectSocket(int sock, uint32_t ip, uint16_t port, Duration timeout);

/**
 * @brief Makes a TCP socket accept connections on a port.
 *
 * @param[in] sock    Socket number.
 * @param[in] port    Local port.
 * @param[in] backlog Connections netd queues before refusing more.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_BADARG @p sock is not an open socket.
 */
Err ListenSocket(int sock, uint16_t port, int backlog);

/**
 * @brief Takes the next connection from a listening socket.
 *
 * @param[in]  sock    Listening socket number.
 * @param[out] conn    Receives the connection's socket number, or -1 on failure.
 * @param[in]  timeout Limit on each wait for a connection: milliseconds, TIMEOUT_POLL or
 *                     TIMEOUT_INFINITE.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_BADARG  @p sock is not an open socket.
 * @retval ERR_TIMEOUT No connection arrived in time.
 * @retval ERR_NOMEM   Out of memory or handles.
 */
Err AcceptSocket(int sock, int *conn, Duration timeout);

/**
 * @brief Writes all of @p buf to a TCP socket, blocking while the tx ring is full.
 *
 * @param[in] sock Socket number.
 * @param[in] buf  Data.
 * @param[in] len  Bytes to send.
 * @return ZUZU_OK once all of it is queued, or an error code.
 * @retval ERR_BADARG  @p sock is not an open socket.
 * @retval ERR_NOTCONN The socket closed without a more specific error.
 */
Err SendSocket(int sock, const void *buf, uint32_t len);

/**
 * @brief Reads whatever a TCP socket has, up to @p cap bytes, waiting if it has nothing.
 *
 * @param[in]  sock    Socket number.
 * @param[out] buf     Data.
 * @param[in]  cap     Size of @p buf.
 * @param[out] len     Receives the bytes read; 0 at end of stream.
 * @param[in]  timeout Limit on each wait for data: milliseconds, TIMEOUT_POLL or
 *                     TIMEOUT_INFINITE.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_BADARG  @p sock is not an open socket.
 * @retval ERR_TIMEOUT No data arrived in time.
 */
Err RecvSocket(int sock, void *buf, uint32_t cap, uint32_t *len, Duration timeout);

/**
 * @brief Waits until something happens on any of the program's sockets.
 *
 * @param[in] timeout Milliseconds, TIMEOUT_POLL or TIMEOUT_INFINITE.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_NOTCONN No socket has been opened yet.
 * @retval ERR_TIMEOUT Nothing happened in time.
 */
Err WaitSocket(Duration timeout);

#ifdef __cplusplus
}
#endif

#endif /* NET_SOCKET_H */
