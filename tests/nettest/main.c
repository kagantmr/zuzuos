#include <net/socket.h>
#include <stdio.h>
#include <string.h>
#include <util/udbg.h>
#include <zuzu/zuzu.h>

#define UDP_PORT 5000
#define TCP_PORT 7000

int main(void)
{
    int udp;
    Err rc = OpenSocket(SOCK_KIND_UDP, &udp);
    if (rc != ZUZU_OK) {
        UserspaceDebugLog("nettest: udp open failed rc=%d", rc);
        return rc;
    }
    rc = BindSocket(udp, UDP_PORT);
    if (rc != ZUZU_OK) {
        UserspaceDebugLog("nettest: udp bind failed rc=%d", rc);
        return rc;
    }

    int listener;
    rc = OpenSocket(SOCK_KIND_TCP, &listener);
    if (rc != ZUZU_OK) {
        UserspaceDebugLog("nettest: tcp open failed rc=%d", rc);
        return rc;
    }
    rc = ListenSocket(listener, TCP_PORT, 4);
    if (rc != ZUZU_OK) {
        UserspaceDebugLog("nettest: tcp listen failed rc=%d", rc);
        return rc;
    }
    UserspaceDebugLog("nettest: udp echo on %d, tcp echo on %d", UDP_PORT, TCP_PORT);

    uint8_t buf[SOCK_DGRAM_MAX];
    int client = -1;
    for (;;) {
        bool busy = false;

        uint32_t ip;
        uint16_t port;
        uint32_t n;
        if (RecvSocketFrom(udp, buf, sizeof(buf), &n, &ip, &port, TIMEOUT_POLL) == ZUZU_OK) {
            busy = true;
            if (n >= 4 && memcmp(buf, "quit", 4) == 0)
                break;
            SendSocketTo(udp, ip, port, buf, (uint16_t)n);
        }

        if (client < 0 && AcceptSocket(listener, &client, TIMEOUT_POLL) == ZUZU_OK) {
            busy = true;
            UserspaceDebugLog("nettest: tcp client accepted");
        }

        if (client >= 0) {
            rc = RecvSocket(client, buf, sizeof(buf), &n, TIMEOUT_POLL);
            if (rc == ZUZU_OK && n > 0) {
                busy = true;
                SendSocket(client, buf, n);
            } else if (rc != ERR_TIMEOUT) {
                busy = true;
                UserspaceDebugLog("nettest: tcp client done rc=%d", rc);
                CloseSocket(client);
                client = -1;
            }
        }

        if (!busy)
            WaitSocket(TIMEOUT_INFINITE);
    }

    if (client >= 0)
        CloseSocket(client);
    CloseSocket(listener);
    CloseSocket(udp);
    return 0;
}
