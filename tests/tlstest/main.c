/**
 * @file
 * @brief tlstest: fetch "/" from an HTTPS server by address and say how the connection went.
 */

#include <net/nettypes.h>
#include <net/socket.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tls/tls.h>
#include <zuzu/uptime.h>

#define LIMIT_MS 15000u

/** @brief Waits for the socket, up to a deadline. */
static bool Wait(uint64_t deadline)
{
    WaitSocket(200);
    return GetUptimeMs() < deadline;
}

int main(int argc, char **argv)
{
    uint32_t ip;
    if (argc < 4 || argc > 5 || !ParseIpv4(argv[1], &ip)) {
        printf("usage: tlstest <ip> <port> <host name> [<roots file>]\n");
        return 2;
    }
    if (argc == 5)
        SetTlsRoots(argv[4]);

    int sock;
    Err rc = OpenSocket(SOCK_KIND_TCP, &sock);
    if (rc == ZUZU_OK)
        rc = ConnectSocket(sock, ip, (uint16_t)atoi(argv[2]), 5000);
    if (rc != ZUZU_OK) {
        printf("tlstest: FAIL connect: %s\n", StrToError(rc));
        return 1;
    }

    uint64_t start = GetUptimeMs();
    const char *why;
    TlsConn *c = OpenTls(sock, argv[3], &why);
    if (!c) {
        printf("tlstest: FAIL open: %s\n", why);
        return 1;
    }
    uint64_t opened = GetUptimeMs();
    while ((rc = HandshakeTls(c)) == ERR_TIMEOUT && Wait(start + LIMIT_MS))
        ;
    if (rc != ZUZU_OK) {
        printf("tlstest: FAIL handshake: %s\n", rc == ERR_TIMEOUT ? "timeout" : GetTlsErrorText(c));
        CloseTls(c);
        return 1;
    }
    const char *suite;
    const char *version = GetTlsVersion(c, &suite);
    printf("tlstest: %s %s, roots %lu ms, handshake %lu ms\n", version, suite,
           (unsigned long)(opened - start), (unsigned long)(GetUptimeMs() - opened));

    char buf[4096];
    int len = snprintf(buf, sizeof(buf), "GET / HTTP/1.0\r\nHost: %s\r\n\r\n", argv[3]);
    for (int sent = 0; sent < len;) {
        int n = SendTls(c, buf + sent, (size_t)(len - sent));
        if (n < 0 && n != ERR_TIMEOUT) {
            printf("tlstest: FAIL send: %s\n", GetTlsErrorText(c));
            return 1;
        }
        sent += n > 0 ? n : 0;
    }
    unsigned long total = 0;
    unsigned sum = 0;
    start = GetUptimeMs();
    int n;
    while ((n = RecvTls(c, buf, sizeof(buf))) > 0 || (n == ERR_TIMEOUT && Wait(start + LIMIT_MS))) {
        for (int i = 0; i < n; i++)
            sum = sum * 31u + (uint8_t)buf[i];
        total += n > 0 ? (unsigned long)n : 0;
    }
    printf("tlstest: %s %lu bytes, sum %08x, %lu ms\n", n == 0 ? "OK" : "FAIL cut after", total,
           sum, (unsigned long)(GetUptimeMs() - start));
    CloseTls(c);
    CloseSocket(sock);
    return n == 0 ? 0 : 1;
}
