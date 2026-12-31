#include "api/socket.h"
#include "api/session.h"
#include "ipv4/ip.h"
#include "netif/netif.h"
#include "tcp/tcp.h"
#include "tcp/tcp_pcb.h"
#include "udp/port.h"
#include "udp/udp.h"
#include <malloc.h>
#include <string.h>
#include <util/log.h>
#include <zuzu/zuzu.h>

#define SOCK_HASH 32

static ListHead g_by_id[SOCK_HASH];
static ListHead g_by_port[SOCK_HASH];
static uint32_t g_next_id = 1;

static Socket *SockOf(int slot) { return TcpGetCtx(slot); }

static void SocketTcpTx(Socket *s);

/** @brief Tells the program that @p s changed, unless it has closed it. */
static void SocketKick(const Socket *s)
{
    if (s->session)
        NotifySession(s->session);
}

static void SocketUdpRx(NetInterface *in, Ipv4Addr src_ip, NetPort src_port, NetPort dst_port,
                        const uint8_t *data, uint16_t len)
{
    Socket *s = SocketByPort(dst_port);
    if (!s)
        return;
    if (s->nif && s->nif_strong && s->nif != in)
        return;
    if (s->shm->state == SOCK_STATE_CLOSED)
        return;
    size_t rec = (sizeof(SockDgramHdr) + len + 3) & ~3U;
    uint32_t tail = LoadShmRingTail(&s->shm->rx);
    uint32_t used = s->rx_head - tail;
    if (used > SOCK_RING_SIZE)
        used = SOCK_RING_SIZE; /* corrupted tail: treat as full */
    if (rec > SOCK_RING_SIZE - used) {
        s->shm->rx_dropped++;
        return;
    }
    SockDgramHdr h = {.peer_ip = src_ip, .peer_port = src_port, .len = len};
    WriteShmRingAt(GetSocketRxData(s->shm), SOCK_RING_SIZE, s->rx_head, &h, sizeof(h));
    WriteShmRingAt(GetSocketRxData(s->shm), SOCK_RING_SIZE, s->rx_head + sizeof(h), data, len);
    s->rx_head += rec;
    PublishShmRingHead(&s->shm->rx, s->rx_head);
    SocketKick(s);
}

void SocketInit(void)
{
    for (int i = 0; i < SOCK_HASH; i++) {
        ListInit(&g_by_id[i]);
        ListInit(&g_by_port[i]);
    }
}

Err SocketOpen(Session *session, uint32_t kind, Handle mem, Socket **out)
{
    if (kind != SOCK_KIND_UDP && kind != SOCK_KIND_TCP)
        return ERR_NOSYS;
    SessionSockets *owned = SocketsOf(session);
    if (owned->nsockets >= SESSION_SOCKETS_MAX)
        return ERR_NOMEM;
    size_t size;
    TRY(QueryHandleSize(mem, &size));
    if (size < SOCK_MEM_BYTES)
        return ERR_BADARG;

    Socket *sock = calloc(1, sizeof(Socket));
    if (!sock)
        return ERR_NOMEM;
    Err rc = MapSharedMemory(&sock->mem, mem, PROT_RW);
    if (rc != ZUZU_OK) {
        free(sock);
        return rc;
    }
    sock->pcb = -1;
    sock->shm = sock->mem.ptr;
    memset(sock->shm, 0, sizeof(SockShm));
    InitShmRing(&sock->shm->tx, SOCK_RING_SIZE);
    InitShmRing(&sock->shm->rx, SOCK_RING_SIZE);
    sock->shm->state = SOCK_STATE_OPEN;
    sock->kind = kind;
    sock->session = session;
    sock->id = g_next_id++;
    if (sock->id == 0)
        sock->id = g_next_id++;
    ListAddTail(&sock->id_node, &g_by_id[sock->id % SOCK_HASH].node);
    ListAddTail(&sock->sess_node, &owned->sockets.node);
    owned->nsockets++;
    *out = sock;
    return ZUZU_OK;
}

Socket *SocketFor(uint32_t id, const Session *session)
{
    ListNode *pos;
    LIST_FOR_EACH(pos, &g_by_id[id % SOCK_HASH].node)
    {
        Socket *s = container_of(pos, Socket, id_node);
        if (s->id == id && s->session == session)
            return s;
    }
    return NULL;
}

Err SocketBind(Socket *s, NetPort port)
{
    if (s->port != 0)
        return ERR_BUSY;
    if (s->kind != SOCK_KIND_UDP)
        return ERR_BADTYPE;
    if (port == 0) {
        port = PortAlloc();
        if (!port)
            return ERR_NOMEM;
        s->port_alloced = true;
    } else {
        if (!PortReserve(port))
            return ERR_DUPLICATE;
    }
    Err rc = UdpBind(port, SocketUdpRx);
    if (rc != ZUZU_OK) {
        s->port_alloced = false;
        PortRelease(port);
        return rc;
    }
    s->port = port;
    ListAddTail(&s->port_node, &g_by_port[port % SOCK_HASH].node);
    s->shm->local_port = port;
    s->shm->local_ip = s->nif ? s->nif->ip : netif.ip;
    s->shm->state = SOCK_STATE_BOUND;

    return ZUZU_OK;
}

/** @brief Applies a SockOpt to UDP socket @p s. */
Err SocketSetOpt(Socket *s, uint32_t opt, uint32_t value)
{
    if (s->kind != SOCK_KIND_UDP)
        return ERR_BADTYPE;
    switch (opt) {
    case SOCK_OPT_IF_WEAK:
    case SOCK_OPT_IF_STRONG:
        if (value == SOCK_IFINDEX_ANY) {
            s->nif = NULL;
            s->nif_strong = false;
            return ZUZU_OK;
        }
        if (value >= NETIF_MAX || !NetifAttached(&netifs[value]) || &netifs[value] == &netif_lo)
            return ERR_NOENT;
        s->nif = &netifs[value];
        s->nif_strong = opt == SOCK_OPT_IF_STRONG;
        if (s->port)
            s->shm->local_ip = s->nif->ip;
        return ZUZU_OK;
    case SOCK_OPT_BROADCAST:
        s->broadcast = value != 0;
        return ZUZU_OK;
    default:
        return ERR_BADARG;
    }
}

static bool SocketTxPending(Socket *s) { return LoadShmRingHead(&s->shm->tx) != s->tx_tail; }

static void SocketDetach(Socket *s)
{
    ListRemove(&s->id_node);
    ListRemove(&s->sess_node);
    SocketsOf(s->session)->nsockets--;
    s->session = NULL;
}

static void SocketFree(Socket *s)
{
    if (s->port) {
        ListRemove(&s->port_node);
        UdpUnbind(s->port);
        PortRelease(s->port);
    }
    if (!s->closing)
        SocketDetach(s);
    s->shm->state = SOCK_STATE_CLOSED;
    FreeSharedMemory(&s->mem);
    free(s);
}

static void SocketFinishClose(Socket *s)
{
    if (s->pcb >= 0) {
        TcpSetCtx(s->pcb, NULL);
        TcpClose(s->pcb);
        s->pcb = -1;
    }
    SocketFree(s);
}

void SocketClose(Socket *s)
{
    if (s->kind == SOCK_KIND_TCP) {
        if (s->listener) {
            for (int i = 0; i < s->accept_n; i++) {
                TcpSetCtx(s->accept_q[i], NULL);
                TcpClose(s->accept_q[i]);
            }
            s->accept_n = 0;
        } else {
            SocketTcpTx(s);
            if (s->pcb >= 0 && SocketTxPending(s)) {
                SocketDetach(s);
                s->closing = true;
                return;
            }
        }
    }
    SocketFinishClose(s);
}

void SocketCloseAll(Session *session)
{
    ListNode *pos, *n;
    LIST_FOR_EACH_SAFE(pos, n, &SocketsOf(session)->sockets.node)
    {
        SocketClose(container_of(pos, Socket, sess_node));
    }
}

Socket *SocketByPort(NetPort p)
{
    ListNode *pos;
    LIST_FOR_EACH(pos, &g_by_port[p % SOCK_HASH].node)
    {
        Socket *s = container_of(pos, Socket, port_node);
        if (s->port == p)
            return s;
    }
    return NULL;
}

static void SocketTcpRx(Socket *s)
{
    if (s->pcb < 0 || s->listener)
        return;
    uint32_t used = s->rx_head - LoadShmRingTail(&s->shm->rx);
    if (used > SOCK_RING_SIZE)
        used = SOCK_RING_SIZE;
    uint32_t room = SOCK_RING_SIZE - used;
    uint32_t moved = 0;
    bool drained = false;

    uint8_t buf[512];
    while (room) {
        uint16_t want = (uint16_t)MIN(room, sizeof(buf));
        int n = TcpRecv(s->pcb, buf, want);
        if (n <= 0) {
            drained = true;
            break;
        }
        WriteShmRingAt(GetSocketRxData(s->shm), SOCK_RING_SIZE, s->rx_head, buf, (uint32_t)n);
        s->rx_head += (uint32_t)n;
        room -= (uint32_t)n;
        moved += (uint32_t)n;
    }

    if (moved)
        PublishShmRingHead(&s->shm->rx, s->rx_head);
    bool eof = s->peer_closed && drained && !(s->shm->flags & SOCK_F_EOF);
    if (eof)
        s->shm->flags |= SOCK_F_EOF;
    if (moved || eof)
        SocketKick(s);
}

static void SocketTcpTx(Socket *s)
{
    if (s->pcb < 0 || s->listener)
        return;
    uint32_t head = LoadShmRingHead(&s->shm->tx);
    uint32_t avail = head - s->tx_tail;
    if (avail == 0)
        return;
    if (avail > SOCK_RING_SIZE) {
        s->tx_tail = head;
        PublishShmRingTail(&s->shm->tx, s->tx_tail);
        return;
    }
    uint32_t sent = 0;

    uint8_t buf[512];
    while (avail) {
        uint16_t chunk = (uint16_t)MIN(avail, sizeof(buf));
        ReadShmRingAt(GetSocketTxData(s->shm), SOCK_RING_SIZE, s->tx_tail, buf, chunk);
        int n = TcpSend(s->pcb, buf, chunk);
        if (n <= 0)
            break;
        s->tx_tail += (uint32_t)n;
        avail -= (uint32_t)n;
        sent += (uint32_t)n;
        if (n < chunk)
            break;
    }

    if (sent) {
        PublishShmRingTail(&s->shm->tx, s->tx_tail);
        SocketKick(s);
    }
}

static void SockOnEstablished(int slot)
{
    Socket *s = SockOf(slot);
    if (!s)
        return;
    if (s->listener && slot != s->pcb) {
        if (s->accept_n < SOCK_ACCEPT_MAX) {
            s->accept_q[s->accept_n++] = slot;
            s->shm->accept_pending = (uint32_t)s->accept_n;
            SocketKick(s);
        } else {
            TcpClose(slot);
        }
        return;
    }
    s->shm->state = SOCK_STATE_ESTABLISHED;
    SocketKick(s);
}

static void SockOnData(int slot)
{
    Socket *s = SockOf(slot);
    if (s && !s->listener && !s->closing)
        SocketTcpRx(s);
}

static void SockOnWritable(int slot)
{
    Socket *s = SockOf(slot);
    if (!s || s->listener)
        return;
    SocketTcpTx(s);
    if (s->closing && !SocketTxPending(s))
        SocketFinishClose(s);
}

static void SockOnClose(int slot)
{
    Socket *s = SockOf(slot);
    if (!s || s->listener || s->closing)
        return;
    s->peer_closed = true;
    SocketTcpRx(s);
}

static void SockOnClosed(int slot, int err)
{
    Socket *s = SockOf(slot);
    if (!s)
        return;
    if (s->listener && slot != s->pcb) {
        for (int i = 0; i < s->accept_n; i++) {
            if (s->accept_q[i] != slot)
                continue;
            memmove(&s->accept_q[i], &s->accept_q[i + 1],
                    (size_t)(s->accept_n - i - 1) * sizeof(s->accept_q[0]));
            s->accept_n--;
            break;
        }
        s->shm->accept_pending = (uint32_t)s->accept_n;
        return;
    }
    s->pcb = -1;
    if (s->closing) {
        SocketFree(s);
        return;
    }
    s->shm->error = err;
    s->shm->state = SOCK_STATE_CLOSED;
    SocketKick(s);
}

static const TcpCallbacks g_sock_cb = {
    .on_established = SockOnEstablished,
    .on_data = SockOnData,
    .on_writable = SockOnWritable,
    .on_close = SockOnClose,
    .on_closed = SockOnClosed,
};

static void SocketPumpOne(Socket *s)
{
    if (s->kind == SOCK_KIND_TCP) {
        SocketTcpRx(s);
        SocketTcpTx(s);
        return;
    }
    uint32_t head = LoadShmRingHead(&s->shm->tx);
    uint32_t avail = head - s->tx_tail;
    if (avail == 0)
        return;
    if (avail > SOCK_RING_SIZE) {
        s->tx_tail = head;
        PublishShmRingTail(&s->shm->tx, head);
        return;
    }

    int budget = 16;
    while (avail >= sizeof(SockDgramHdr) && budget--) {
        SockDgramHdr h;
        ReadShmRingAt(GetSocketTxData(s->shm), SOCK_RING_SIZE, s->tx_tail, &h, sizeof(h));
        uint32_t rec = (sizeof(h) + h.len + 3) & ~3u;
        if (h.len > SOCK_DGRAM_LIMIT || rec > avail) {
            s->tx_tail = head;
            break;
        }
        static uint8_t buf[SOCK_DGRAM_LIMIT];
        ReadShmRingAt(GetSocketTxData(s->shm), SOCK_RING_SIZE, s->tx_tail + sizeof(h), buf, h.len);
        if (s->port) {
            bool bcast = h.peer_ip == BROADCAST_IP || IpIsSubnetBroadcast(h.peer_ip);
            int rc = ZUZU_OK;
            if (!bcast || s->broadcast) {
                if (s->nif && (s->nif_strong || bcast))
                    rc = UdpSendVia(s->nif, h.peer_ip, s->port, h.peer_port, buf, h.len);
                else
                    rc = UdpSendFrom(s->nif ? s->nif->ip : 0, h.peer_ip, s->port, h.peer_port, buf,
                                     h.len);
            }
            if (rc == ERR_BUFFULL)
                break;
        }
        s->tx_tail += rec;
        avail -= rec;
    }
    PublishShmRingTail(&s->shm->tx, s->tx_tail);
}

void SocketPump(void)
{
    for (int i = 0; i < SOCK_HASH; i++) {
        ListNode *pos;
        LIST_FOR_EACH(pos, &g_by_id[i].node)
        SocketPumpOne(container_of(pos, Socket, id_node));
    }
}

Err SocketConnect(Socket *s, uint32_t ip, NetPort port)
{
    if (s->kind != SOCK_KIND_TCP)
        return ERR_BADTYPE;
    if (s->pcb >= 0 || s->listener)
        return ERR_BUSY;
    int slot = TcpConnect(ip, port, &g_sock_cb, s);
    if (slot < 0)
        return slot;
    s->pcb = slot;
    s->shm->remote_ip = ip;
    s->shm->remote_port = port;
    s->shm->state = SOCK_STATE_CONNECTING;
    return ZUZU_OK;
}

Err SocketListen(Socket *s, NetPort port, int backlog)
{
    if (s->kind != SOCK_KIND_TCP)
        return ERR_BADTYPE;
    if (s->pcb >= 0 || s->listener)
        return ERR_BUSY;
    if (port == 0)
        return ERR_BADARG;
    if (TcpPcbFindListener(0, port) >= 0)
        return ERR_DUPLICATE;
    int slot = TcpListen(port, backlog, &g_sock_cb, s);
    if (slot < 0)
        return slot;
    s->pcb = slot;
    s->listener = true;
    s->shm->local_ip = 0;
    s->shm->local_port = port;
    s->shm->state = SOCK_STATE_LISTENING;
    return ZUZU_OK;
}

Err SocketAccept(Socket *listener, Handle mem, Socket **out)
{
    if (!listener->listener)
        return ERR_BADARG;
    if (listener->accept_n == 0)
        return ERR_BUFEMPTY;

    Socket *ns;
    TRY(SocketOpen(listener->session, SOCK_KIND_TCP, mem, &ns));

    int slot = listener->accept_q[0];
    memmove(&listener->accept_q[0], &listener->accept_q[1],
            (size_t)(listener->accept_n - 1) * sizeof(listener->accept_q[0]));
    listener->accept_n--;
    listener->shm->accept_pending = (uint32_t)listener->accept_n;

    const TcpPcb *pcb = &tcp_pcbs[slot];
    ns->pcb = slot;
    ns->peer_closed = (pcb->state == TCP_CLOSE_WAIT);
    ns->shm->local_ip = pcb->local_ip;
    ns->shm->local_port = pcb->local_port;
    ns->shm->remote_ip = pcb->remote_ip;
    ns->shm->remote_port = pcb->remote_port;
    ns->shm->state = SOCK_STATE_ESTABLISHED;
    TcpSetCtx(slot, ns);
    SocketTcpRx(ns);
    *out = ns;
    return ZUZU_OK;
}
