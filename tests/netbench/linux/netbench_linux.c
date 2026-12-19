/**
 * @file netbench_linux.c
 *
 * @brief Linux port of the netbench server, for baseline runs against the same host script.
 *
 * Speaks the same protocol as tests/netbench/main.c, so scripts/netbench.py drives either system
 * unchanged. Like the zuzuOS server it is one thread that serves one TCP client at a time and
 * polls the UDP sockets between clients. Socket options are left at the kernel defaults.
 *
 * Build on the target:  cc -O2 -Wall -o netbench_linux netbench_linux.c
 * Run:                  ./netbench_linux        (exits on a "quit" datagram to port 5204)
 *
 * Wire protocol (all integers little-endian):
 *   tcp-rx   port 5201  client sends u64 N, then N bytes; server replies u64 bytes received.
 *   tcp-tx   port 5202  client sends u64 N; server sends N bytes and closes.
 *   udp-echo port 5203  every datagram is echoed unchanged.
 *   udp-rx   port 5204  datagrams start with u32 seq; "done" makes the server reply
 *                       u32 received, u32 highest_seq + 1, and reset its counters; "quit" exits.
 */

#include <arpa/inet.h>
#include <endian.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define PORT_TCP_RX 5201
#define PORT_TCP_TX 5202
#define PORT_UDP_ECHO 5203
#define PORT_UDP_RX 5204
#define CHUNK_BYTES 8192u
#define DGRAM_MAX 65536u

typedef struct {
    uint32_t received;
    uint32_t highest;
} UdpRxState;

/** @brief Read exactly @p len bytes; false on error or end of stream. */
static bool RecvExact(int sock, void *buf, size_t len)
{
    uint8_t *p = buf;
    size_t got = 0;
    while (got < len) {
        ssize_t r = recv(sock, p + got, len - got, 0);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return false;
        got += (size_t)r;
    }
    return true;
}

/** @brief Send all of @p len bytes; false on error. */
static bool SendAll(int sock, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    while (len) {
        ssize_t r = send(sock, p, len, MSG_NOSIGNAL);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return false;
        p += r;
        len -= (size_t)r;
    }
    return true;
}

/** @brief Read a u64 N, read and discard N bytes, reply with the u64 count received. */
static void ServeTcpRx(int client)
{
    static uint8_t buf[CHUNK_BYTES];
    uint64_t n;
    if (!RecvExact(client, &n, sizeof(n)))
        return;
    n = le64toh(n);
    uint64_t got = 0;
    while (got < n) {
        ssize_t r = recv(client, buf, sizeof(buf), 0);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            break;
        got += (uint64_t)r;
    }
    uint64_t reply = htole64(got);
    SendAll(client, &reply, sizeof(reply));
}

/** @brief Read a u64 N and send N bytes back. */
static void ServeTcpTx(int client)
{
    static uint8_t buf[CHUNK_BYTES];
    uint64_t n;
    if (!RecvExact(client, &n, sizeof(n)))
        return;
    n = le64toh(n);
    uint64_t sent = 0;
    while (sent < n) {
        size_t len = n - sent < sizeof(buf) ? (size_t)(n - sent) : sizeof(buf);
        if (!SendAll(client, buf, len))
            return;
        sent += len;
    }
}

/** @brief Count one udp-rx datagram, answer and reset on "done"; true on "quit". */
static bool ServeUdpRx(int sock, UdpRxState *st, const uint8_t *buf, ssize_t len,
                       const struct sockaddr_in *from)
{
    if (len == 4 && memcmp(buf, "quit", 4) == 0)
        return true;
    if (len == 4 && memcmp(buf, "done", 4) == 0) {
        uint32_t reply[2] = {htole32(st->received), htole32(st->highest)};
        sendto(sock, reply, sizeof(reply), 0, (const struct sockaddr *)from, sizeof(*from));
        st->received = 0;
        st->highest = 0;
        return false;
    }
    if (len < 4)
        return false;
    uint32_t seq;
    memcpy(&seq, buf, sizeof(seq));
    seq = le32toh(seq);
    st->received++;
    if (seq + 1 > st->highest)
        st->highest = seq + 1;
    return false;
}

/** @brief Open a socket of @p type bound to @p port on all addresses; listens if TCP. */
static int OpenSocket(int type, uint16_t port)
{
    int s = socket(AF_INET, type, 0);
    if (s < 0)
        return -1;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
        (type == SOCK_STREAM && listen(s, 1) < 0)) {
        close(s);
        return -1;
    }
    return s;
}

int main(void)
{
    int tcp_rx = OpenSocket(SOCK_STREAM, PORT_TCP_RX);
    int tcp_tx = OpenSocket(SOCK_STREAM, PORT_TCP_TX);
    int udp_echo = OpenSocket(SOCK_DGRAM, PORT_UDP_ECHO);
    int udp_rx = OpenSocket(SOCK_DGRAM, PORT_UDP_RX);
    if (tcp_rx < 0 || tcp_tx < 0 || udp_echo < 0 || udp_rx < 0) {
        perror("netbench: socket setup failed");
        return 1;
    }
    printf("netbench: tcp %d/%d, udp %d/%d\n", PORT_TCP_RX, PORT_TCP_TX, PORT_UDP_ECHO,
           PORT_UDP_RX);
    fflush(stdout);

    UdpRxState st = {0};
    static uint8_t buf[DGRAM_MAX];
    struct pollfd fds[4] = {
        {.fd = tcp_rx, .events = POLLIN},
        {.fd = tcp_tx, .events = POLLIN},
        {.fd = udp_echo, .events = POLLIN},
        {.fd = udp_rx, .events = POLLIN},
    };

    for (;;) {
        if (poll(fds, 4, -1) < 0) {
            if (errno == EINTR)
                continue;
            perror("netbench: poll");
            return 1;
        }

        for (int i = 0; i < 2; i++) {
            if (!(fds[i].revents & POLLIN))
                continue;
            int c = accept(fds[i].fd, NULL, NULL);
            if (c < 0)
                continue;
            if (i == 0)
                ServeTcpRx(c);
            else
                ServeTcpTx(c);
            close(c);
        }

        struct sockaddr_in from;
        socklen_t flen;
        ssize_t n;
        if (fds[2].revents & POLLIN) {
            flen = sizeof(from);
            while ((n = recvfrom(udp_echo, buf, sizeof(buf), MSG_DONTWAIT, (struct sockaddr *)&from,
                                 &flen)) >= 0) {
                sendto(udp_echo, buf, (size_t)n, 0, (struct sockaddr *)&from, flen);
                flen = sizeof(from);
            }
        }
        if (fds[3].revents & POLLIN) {
            flen = sizeof(from);
            while ((n = recvfrom(udp_rx, buf, sizeof(buf), MSG_DONTWAIT, (struct sockaddr *)&from,
                                 &flen)) >= 0) {
                if (ServeUdpRx(udp_rx, &st, buf, n, &from))
                    return 0;
                flen = sizeof(from);
            }
        }
    }
}
