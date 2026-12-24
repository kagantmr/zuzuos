#ifndef NETD_SOCKET_H
#define NETD_SOCKET_H

#include "base/globals.h"
#include "netif/netif.h"
#include <list.h>
#include <msg/session.h>
#include <proto/socket.h>
#include <zuzu/types.h>

#define SOCK_ACCEPT_MAX 16

typedef struct {
    ListNode sess_node; /* in Session's socket list */
    ListNode id_node;   /* in the id hash */
    ListNode port_node; /* in the port hash, once bound (UDP) */
    uint32_t id;        /* never reused */
    Session *session;   /* owner, or NULL once closing */
    int pcb;            /* for TCP, -1 if none */
    bool listener;
    bool peer_closed;
    bool closing; /* app closed it; netd still drains its tx ring into TCP */
    int accept_n;
    int accept_q[SOCK_ACCEPT_MAX];
    uint32_t kind;
    Shm mem;
    SockShm *shm; /* header in mem */
    NetPort port;
    bool port_alloced;
    uint32_t rx_head, tx_tail;
    NetInterface *nif; /* interface affinity, or NULL */
    bool nif_strong;   /* strong affinity: receive and send only on nif */
    bool broadcast;    /* SOCK_OPT_BROADCAST */
} Socket;

void SocketInit(void);
void SocketPump(void);
/* On success the socket owns mem; on failure it stays the caller's. */
Err SocketOpen(Session *session, uint32_t kind, Handle mem, Socket **out);
Socket *SocketFor(uint32_t id, const Session *session);
Err SocketBind(Socket *s, NetPort port);
Err SocketSetOpt(Socket *s, uint32_t opt, uint32_t value);
Err SocketConnect(Socket *s, uint32_t ip, NetPort port);
Err SocketListen(Socket *s, NetPort port, int backlog);
Err SocketAccept(Socket *listener, Handle mem, Socket **out);
void SocketClose(Socket *s);
void SocketCloseAll(Session *session);
Socket *SocketByPort(NetPort p);

#endif /* NETD_SOCKET_H */
