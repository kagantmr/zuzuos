/**
 * @file tls.h
 *
 * @brief TLS 1.2 and 1.3 client connections over a connected TCP socket.
 *
 * The server's certificate is always checked: against the roots in TLS_ROOTS_PATH, the host name
 * and the current date. Calls never wait for the network, except that sending waits for room in
 * the socket's ring. For newlib programs, from one thread.
 */

#ifndef TLS_TLS_H
#define TLS_TLS_H

#include <stddef.h>
#include <stdint.h>
#include <zuzu/err.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Trusted root certificates, in PEM; written by scripts/gen_cacerts.py. */
#define TLS_ROOTS_PATH "/system/tls/cacert.pem"

/** @brief A TLS connection. */
typedef struct TlsConn TlsConn;

/**
 * @brief Replaces the file roots are read from; call it before the first OpenTls().
 *
 * @param[in] path PEM file, kept by reference.
 */
void SetTlsRoots(const char *path);

/**
 * @brief Prepares a TLS connection; HandshakeTls() starts talking.
 *
 * @param[in]  sock Connected TCP socket. It stays the caller's, to close after CloseTls().
 * @param[in]  host Host name or IP address the certificate has to be for.
 * @param[out] err  Receives why it failed, as text for a person; may be NULL.
 * @return The connection, or NULL.
 */
TlsConn *OpenTls(int sock, const char *host, const char **err);

/**
 * @brief Moves the handshake on as far as received data allows.
 *
 * @param[in] c The connection.
 * @return ZUZU_OK once it is complete, ERR_TIMEOUT to call again when more data arrives, or
 *         another error code; GetTlsErrorText() then says why.
 */
Err HandshakeTls(TlsConn *c);

/**
 * @brief Sends data after the handshake.
 *
 * @param[in] c   The connection.
 * @param[in] buf Data to send.
 * @param[in] len Its length.
 * @return Bytes sent, which may be fewer than @p len; ERR_TIMEOUT to call again with the same
 *         arguments; or another error code.
 */
int SendTls(TlsConn *c, const void *buf, size_t len);

/**
 * @brief Receives data after the handshake.
 *
 * @param[in]  c   The connection.
 * @param[out] buf Receives the data.
 * @param[in]  cap Size of @p buf.
 * @return Bytes received; 0 once the server has ended the connection properly; ERR_TIMEOUT if
 *         there is nothing yet; ERR_CONNRESET if the connection was cut, so that what came before
 *         may be incomplete; or another error code.
 */
int RecvTls(TlsConn *c, void *buf, size_t cap);

/**
 * @brief Describes the last failure.
 *
 * @param[in] c The connection.
 * @return Text for a person, valid until CloseTls().
 */
const char *GetTlsErrorText(const TlsConn *c);

/**
 * @brief Names the protocol version and cipher suite in use.
 *
 * @param[in]  c     The connection, after its handshake.
 * @param[out] suite Receives the cipher suite's name; may be NULL.
 * @return The version, such as "TLSv1.3".
 */
const char *GetTlsVersion(const TlsConn *c, const char **suite);

/**
 * @brief Tells the server the connection is over, if it still can, and frees it.
 *
 * @param[in] c The connection, or NULL.
 */
void CloseTls(TlsConn *c);

#ifdef __cplusplus
}
#endif

#endif /* TLS_TLS_H */
