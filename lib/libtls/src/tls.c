/**
 * @file tls.c
 * @brief TLS client connections with Mbed TLS, on zuzuOS sockets, rndsvc and timesvc.
 */

#include <mbedtls/platform_time.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <msg/client.h>
#include <net/socket.h>
#include <psa/crypto.h>
#include <rnd/rnd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time/time.h>
#include <tls/tls.h>
#include <zuzu/uptime.h>

struct TlsConn {
    mbedtls_ssl_context ssl; /**< Mbed TLS's connection. */
    int sock;                /**< The socket underneath. */
    bool ready;              /**< The handshake is complete. */
    bool failed;             /**< No more can be sent or received. */
    char error[200];         /**< Text for GetTlsErrorText(). */
};

static const char *g_roots_path = TLS_ROOTS_PATH;
static mbedtls_x509_crt g_roots;
static mbedtls_ssl_config g_config;
static bool g_ready;

void SetTlsRoots(const char *path) { g_roots_path = path; }

/** @brief Mbed TLS's clock for intervals, in milliseconds. */
mbedtls_ms_time_t mbedtls_ms_time(void) { return (mbedtls_ms_time_t)GetUptimeMs(); }

/** @brief Mbed TLS's random number generator: rndsvc. */
psa_status_t mbedtls_psa_external_get_random(mbedtls_psa_external_random_context_t *context,
                                             uint8_t *output, size_t output_size,
                                             size_t *output_length)
{
    (void)context;
    static Handle port = HANDLE_NONE;
    *output_length = 0;
    if (port < 0)
        (void)FindService(RND_SERVICE, TIMEOUT_POLL, &port);
    if (port < 0)
        return PSA_ERROR_INSUFFICIENT_ENTROPY;
    size_t done = 0;
    while (done < output_size) {
        size_t n = output_size - done < RND_DATA_MAX ? output_size - done : RND_DATA_MAX;
        if (GetRandom(port, output + done, n) != ZUZU_OK)
            return PSA_ERROR_INSUFFICIENT_ENTROPY;
        done += n;
    }
    *output_length = done;
    return PSA_SUCCESS;
}

/** @brief Mbed TLS's write callback. */
static int SockWrite(void *ctx, const unsigned char *buf, size_t len)
{
    Err rc = SendSocket(((TlsConn *)ctx)->sock, buf, (uint32_t)len);
    return rc == ZUZU_OK ? (int)len : MBEDTLS_ERR_SSL_CONN_EOF;
}

/** @brief Mbed TLS's read callback; never waits. */
static int SockRead(void *ctx, unsigned char *buf, size_t len)
{
    uint32_t n;
    Err rc = RecvSocket(((TlsConn *)ctx)->sock, buf, (uint32_t)len, &n, TIMEOUT_POLL);
    if (rc == ERR_TIMEOUT)
        return MBEDTLS_ERR_SSL_WANT_READ;
    return rc == ZUZU_OK ? (int)n : MBEDTLS_ERR_SSL_CONN_EOF;
}

/** @brief Loads the roots and the configuration all connections share. */
static const char *Setup(void)
{
    if (g_ready)
        return NULL;
    if (psa_crypto_init() != PSA_SUCCESS)
        return "Secure connections need rndsvc for random numbers";

    mbedtls_x509_crt_init(&g_roots);
    mbedtls_ssl_config_init(&g_config);
    /* A positive result counts certificates it could not use; the others are loaded. */
    if (mbedtls_x509_crt_parse_file(&g_roots, g_roots_path) < 0 || g_roots.version == 0) {
        mbedtls_x509_crt_free(&g_roots);
        return "The trusted root certificates could not be read";
    }
    if (mbedtls_ssl_config_defaults(&g_config, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        mbedtls_ssl_config_free(&g_config);
        mbedtls_x509_crt_free(&g_roots);
        return "Out of memory";
    }
    mbedtls_ssl_conf_authmode(&g_config, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&g_config, &g_roots, NULL);
    g_ready = true;
    return NULL;
}

TlsConn *OpenTls(int sock, const char *host, const char **err)
{
    int64_t now;
    const char *why = NULL;
    TlsConn *c = NULL;
    if (!ReadTime(&now))
        why = "The clock is not set yet, so the server's certificate cannot be checked";
    else
        why = Setup();
    if (!why) {
        c = calloc(1, sizeof(*c));
        if (c) {
            c->sock = sock;
            mbedtls_ssl_init(&c->ssl);
            if (mbedtls_ssl_setup(&c->ssl, &g_config) != 0 ||
                mbedtls_ssl_set_hostname(&c->ssl, host) != 0) {
                mbedtls_ssl_free(&c->ssl);
                free(c);
                c = NULL;
            }
        }
        if (!c)
            why = "Out of memory";
        else
            mbedtls_ssl_set_bio(&c->ssl, c, SockWrite, SockRead, NULL);
    }
    if (err)
        *err = why;
    return c;
}

/** @brief Turns an Mbed TLS result into ours, and notes failures. */
static Err Result(TlsConn *c, int rc)
{
    if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE)
        return ERR_TIMEOUT;
    c->failed = true;
    if (rc == MBEDTLS_ERR_SSL_CONN_EOF) {
        snprintf(c->error, sizeof(c->error), "The secure connection was cut");
        return ERR_CONNRESET;
    }
    uint32_t flags = mbedtls_ssl_get_verify_result(&c->ssl);
    if (!c->ready && flags != 0 && flags != UINT32_MAX) {
        const char *what = "it is not valid";
        if (flags & MBEDTLS_X509_BADCERT_CN_MISMATCH)
            what = "it is for a different site";
        else if (flags & MBEDTLS_X509_BADCERT_EXPIRED)
            what = "it has expired";
        else if (flags & MBEDTLS_X509_BADCERT_FUTURE)
            what = "it is not valid yet";
        else if (flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED)
            what = "it is not from a trusted authority";
        snprintf(c->error, sizeof(c->error), "The server's certificate was refused: %s", what);
        return ERR_NOPERM;
    }
    snprintf(c->error, sizeof(c->error), "The secure connection failed (Mbed TLS error -0x%04x)",
             (unsigned)-rc);
    return ERR_IO;
}

Err HandshakeTls(TlsConn *c)
{
    if (c->failed)
        return ERR_NOTCONN;
    int rc = mbedtls_ssl_handshake(&c->ssl);
    if (rc != 0)
        return Result(c, rc);
    c->ready = true;
    return ZUZU_OK;
}

int SendTls(TlsConn *c, const void *buf, size_t len)
{
    if (!c->ready || c->failed)
        return ERR_NOTCONN;
    int n = mbedtls_ssl_write(&c->ssl, buf, len);
    return n >= 0 ? n : Result(c, n);
}

int RecvTls(TlsConn *c, void *buf, size_t cap)
{
    if (!c->ready || c->failed)
        return ERR_NOTCONN;
    int n;
    do {
        n = mbedtls_ssl_read(&c->ssl, buf, cap);
    } while (n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET);
    if (n > 0 || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
        return n > 0 ? n : 0;
    return Result(c, n == 0 ? MBEDTLS_ERR_SSL_CONN_EOF : n);
}

const char *GetTlsErrorText(const TlsConn *c) { return c->error; }

const char *GetTlsVersion(const TlsConn *c, const char **suite)
{
    if (suite)
        *suite = mbedtls_ssl_get_ciphersuite(&c->ssl);
    return mbedtls_ssl_get_version(&c->ssl);
}

void CloseTls(TlsConn *c)
{
    if (!c)
        return;
    if (c->ready && !c->failed)
        mbedtls_ssl_close_notify(&c->ssl);
    mbedtls_ssl_free(&c->ssl);
    free(c);
}
