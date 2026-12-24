/**
 * @file
 * @brief Sockets: the program's side of netd's socket protocol.
 */

#include <msg/client.h>
#include <net/socket.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <zuzu/zuzu.h>

/** @brief One socket, indexed by its socket number. */
typedef struct {
    bool used;        /**< Slot holds an open socket. */
    Shm mem;          /**< Its shared memory. */
    SockShm *shm;     /**< The header in @c mem. */
    uint32_t id;      /**< netd's number for the socket. */
    uint32_t tx_head; /**< Private tx write position; published after each write. */
    uint32_t rx_tail; /**< Private rx read position; published after each read. */
} Sock;

/** @brief netd to open the session with. */
static const char *g_service = NET_SERVICE;
/** @brief The session with netd, shared by all sockets. */
static Conn g_netd;
/** @brief Event netd signals when a socket changes; 0 until the session is open. */
static Handle g_event;
/** @brief Socket table; grows on demand. */
static Sock *g_socks;
/** @brief Slots in g_socks. */
static int g_count;
/** @brief Memory for the next accepted connection, kept across AcceptSocket() retries. */
static Shm g_spare;

void SetSocketService(const char *service) { g_service = service; }

/**
 * @brief Opens the session with netd, if it is not open yet.
 *
 * @return ZUZU_OK, or an error code.
 */
static Err Connect(void)
{
    if (g_netd.open)
        return ZUZU_OK;
    TRY(CreateEvent(&g_event));
    Err rc = OpenConnection(&g_netd,
                            &(ConnSpec){.service = g_service, .event = &g_event, .event_bits = 1});
    if (rc != ZUZU_OK)
        CloseHandle(&g_event);
    return rc;
}

/**
 * @brief Looks up an open socket.
 *
 * @param[in] sock Socket number.
 * @return The socket, or NULL if @p sock is not open.
 */
static Sock *Find(int sock)
{
    if (sock < 0 || sock >= g_count || !g_socks[sock].used)
        return NULL;
    return &g_socks[sock];
}

/**
 * @brief Finds a free socket number, growing the table when it is full.
 *
 * @param[out] sock Receives the number; the slot is not marked used.
 * @return ZUZU_OK, or ERR_NOMEM.
 */
static Err FreeSlot(int *sock)
{
    int i = 0;
    while (i < g_count && g_socks[i].used)
        i++;
    if (i == g_count) {
        int grown = g_count ? g_count * 2 : 8;
        Sock *table = realloc(g_socks, (size_t)grown * sizeof(*table));
        if (!table)
            return ERR_NOMEM;
        memset(table + g_count, 0, (size_t)(grown - g_count) * sizeof(*table));
        g_socks = table;
        g_count = grown;
    }
    *sock = i;
    return ZUZU_OK;
}

/**
 * @brief Makes a socket out of memory that netd accepted.
 *
 * @param[in]     sock Its number.
 * @param[in,out] mem  Its memory; empty afterwards.
 * @param[in]     id   netd's number for it.
 */
static void Install(int sock, Shm *mem, uint32_t id)
{
    g_socks[sock] = (Sock){.used = true, .mem = *mem, .shm = mem->ptr, .id = id};
    *mem = (Shm){0};
}

/**
 * @brief Sends a request that creates a socket, with the socket's memory.
 *
 * @param[in]  req Request.
 * @param[in]  len Its length.
 * @param[in]  mem Memory for the socket.
 * @param[out] id  Receives netd's number for it.
 * @return ZUZU_OK, or an error code.
 */
static Err CallWithMem(const void *req, uint32_t len, const Shm *mem, uint32_t *id)
{
    SockOpenReply rep;
    CallSpec call = {.req = req,
                     .req_len = len,
                     .rep = &rep,
                     .rep_size = sizeof(rep),
                     .give = &mem->mem,
                     .give_perms = PERM_MAP | PERM_WRITE};
    TRY(CallServiceEx(g_netd.port, &call));
    *id = rep.sock;
    return ZUZU_OK;
}

/**
 * @brief Waits until netd signals this program.
 *
 * @param[in] timeout Longest wait.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_TIMEOUT Nothing happened in time.
 */
static Err Wait(Duration timeout) { return WaitOnEvent(g_event, timeout, 0, false).status; }

/**
 * @brief Tells why a closed socket closed.
 *
 * @param[in] s         Socket.
 * @param[in] otherwise Result if it closed in an orderly way.
 * @return The reason.
 */
static Err ClosedErr(const Sock *s, Err otherwise)
{
    Err err = s->shm->error;
    return err != ZUZU_OK ? err : otherwise;
}

Err OpenSocket(SockType kind, int *sock)
{
    *sock = -1;
    int slot = -1;
    TRY(Connect());
    TRY(FreeSlot(&slot));
    Shm mem;
    TRY(CreateSharedMemory(&mem, SOCK_MEM_BYTES));
    SockOpenRequest req = {.op = SOCK_OPEN, .kind = kind};
    uint32_t id = 0;
    Err rc = CallWithMem(&req, sizeof(req), &mem, &id);
    if (rc != ZUZU_OK) {
        FreeSharedMemory(&mem);
        return rc;
    }
    Install(slot, &mem, id);
    *sock = slot;
    return ZUZU_OK;
}

Err BindSocket(int sock, uint16_t port)
{
    const Sock *s = Find(sock);
    if (!s)
        return ERR_BADARG;
    SockBindRequest req = {.op = SOCK_BIND, .sock = s->id, .port = port};
    return CallService(g_netd.port, &req, sizeof(req), NULL, 0);
}

Err SetSocketOption(int sock, uint32_t opt, uint32_t value)
{
    const Sock *s = Find(sock);
    if (!s)
        return ERR_BADARG;
    SockOptRequest req = {.op = SOCK_SETOPT, .sock = s->id, .opt = opt, .value = value};
    return CallService(g_netd.port, &req, sizeof(req), NULL, 0);
}

Err SendSocketTo(int sock, uint32_t ip, uint16_t port, const void *buf, uint16_t len)
{
    Sock *s = Find(sock);
    if (!s)
        return ERR_BADARG;
    if (len > SOCK_DGRAM_LIMIT)
        return ERR_OVERFLOW;
    if (s->shm->state == SOCK_STATE_CLOSED)
        return ERR_NOTCONN;
    uint32_t rec = (sizeof(SockDgramHdr) + len + 3u) & ~3u;
    uint32_t used = s->tx_head - LoadShmRingTail(&s->shm->tx);
    if (used > SOCK_RING_SIZE || rec > SOCK_RING_SIZE - used)
        return ERR_BUFFULL;

    uint8_t *ring = GetSocketTxData(s->shm);
    SockDgramHdr h = {.peer_ip = ip, .peer_port = port, .len = len};
    WriteShmRingAt(ring, SOCK_RING_SIZE, s->tx_head, &h, sizeof(h));
    WriteShmRingAt(ring, SOCK_RING_SIZE, s->tx_head + sizeof(h), buf, len);
    s->tx_head += rec;
    PublishShmRingHead(&s->shm->tx, s->tx_head);
    NotifyConnection(&g_netd);
    return ZUZU_OK;
}

Err RecvSocketFrom(int sock, void *buf, uint32_t cap, uint32_t *len, uint32_t *ip, uint16_t *port,
                   Duration timeout)
{
    *len = 0;
    Sock *s = Find(sock);
    if (!s)
        return ERR_BADARG;
    const uint8_t *ring = GetSocketRxData(s->shm);
    for (;;) {
        uint32_t head = LoadShmRingHead(&s->shm->rx);
        uint32_t avail = head - s->rx_tail;
        if (avail >= sizeof(SockDgramHdr)) {
            SockDgramHdr h = {0};
            uint32_t rec = UINT32_MAX;
            if (avail <= SOCK_RING_SIZE) {
                ReadShmRingAt(ring, SOCK_RING_SIZE, s->rx_tail, &h, sizeof(h));
                rec = (sizeof(h) + h.len + 3u) & ~3u;
            }
            if (h.len > SOCK_DGRAM_LIMIT || rec > avail) {
                s->rx_tail = head;
                PublishShmRingTail(&s->shm->rx, head);
                return ERR_MALFORMED;
            }
            *len = h.len < cap ? h.len : cap;
            ReadShmRingAt(ring, SOCK_RING_SIZE, s->rx_tail + sizeof(h), buf, *len);
            if (ip)
                *ip = h.peer_ip;
            if (port)
                *port = h.peer_port;
            s->rx_tail += rec;
            PublishShmRingTail(&s->shm->rx, s->rx_tail);
            return ZUZU_OK;
        }
        if (s->shm->state == SOCK_STATE_CLOSED)
            return ERR_NOTCONN;
        if (timeout == TIMEOUT_POLL)
            return ERR_TIMEOUT;
        TRY(Wait(timeout));
    }
}

Err CloseSocket(int sock)
{
    Sock *s = Find(sock);
    if (!s)
        return ERR_BADARG;
    SockRequest req = {.op = SOCK_CLOSE, .sock = s->id};
    Err rc = CallService(g_netd.port, &req, sizeof(req), NULL, 0);
    FreeSharedMemory(&s->mem);
    *s = (Sock){0};
    return rc;
}

Err ConnectSocket(int sock, uint32_t ip, uint16_t port, Duration timeout)
{
    const Sock *s = Find(sock);
    if (!s)
        return ERR_BADARG;
    SockConnectRequest req = {.op = SOCK_CONNECT, .sock = s->id, .ip = ip, .port = port};
    TRY(CallService(g_netd.port, &req, sizeof(req), NULL, 0));
    for (;;) {
        uint32_t state = s->shm->state;
        if (state == SOCK_STATE_ESTABLISHED)
            return ZUZU_OK;
        if (state == SOCK_STATE_CLOSED)
            return ClosedErr(s, ERR_NOTCONN);
        if (timeout == TIMEOUT_POLL)
            return ERR_TIMEOUT;
        TRY(Wait(timeout));
    }
}

Err ListenSocket(int sock, uint16_t port, int backlog)
{
    const Sock *s = Find(sock);
    if (!s)
        return ERR_BADARG;
    SockListenRequest req = {
        .op = SOCK_LISTEN, .sock = s->id, .port = port, .backlog = (uint32_t)backlog};
    return CallService(g_netd.port, &req, sizeof(req), NULL, 0);
}

Err AcceptSocket(int sock, int *conn, Duration timeout)
{
    *conn = -1;
    const Sock *listener = Find(sock);
    if (!listener)
        return ERR_BADARG;
    SockRequest req = {.op = SOCK_ACCEPT, .sock = listener->id};

    int slot = -1;
    TRY(FreeSlot(&slot));
    if (!g_spare.ptr)
        TRY(CreateSharedMemory(&g_spare, SOCK_MEM_BYTES));
    for (;;) {
        uint32_t id = 0;
        Err rc = CallWithMem(&req, sizeof(req), &g_spare, &id);
        if (rc == ZUZU_OK) {
            Install(slot, &g_spare, id);
            *conn = slot;
            return ZUZU_OK;
        }
        if (rc != ERR_BUFEMPTY)
            return rc;
        if (timeout == TIMEOUT_POLL)
            return ERR_TIMEOUT;
        TRY(Wait(timeout));
    }
}

Err WaitSocket(Duration timeout) { return g_netd.open ? Wait(timeout) : ERR_NOTCONN; }

Err SendSocket(int sock, const void *buf, uint32_t len)
{
    Sock *s = Find(sock);
    if (!s)
        return ERR_BADARG;
    uint8_t *ring = GetSocketTxData(s->shm);
    const uint8_t *p = buf;
    while (len) {
        if (s->shm->state == SOCK_STATE_CLOSED)
            return ClosedErr(s, ERR_NOTCONN);
        uint32_t used = s->tx_head - LoadShmRingTail(&s->shm->tx);
        uint32_t room = used < SOCK_RING_SIZE ? SOCK_RING_SIZE - used : 0;
        if (room == 0) {
            TRY(Wait(TIMEOUT_INFINITE));
            continue;
        }
        uint32_t n = len < room ? len : room;
        WriteShmRingAt(ring, SOCK_RING_SIZE, s->tx_head, p, n);
        s->tx_head += n;
        p += n;
        len -= n;
        PublishShmRingHead(&s->shm->tx, s->tx_head);
        NotifyConnection(&g_netd);
    }
    return ZUZU_OK;
}

Err RecvSocket(int sock, void *buf, uint32_t cap, uint32_t *len, Duration timeout)
{
    *len = 0;
    Sock *s = Find(sock);
    if (!s)
        return ERR_BADARG;
    const uint8_t *ring = GetSocketRxData(s->shm);
    for (;;) {
        bool eof = s->shm->flags & SOCK_F_EOF;
        bool closed = s->shm->state == SOCK_STATE_CLOSED;
        uint32_t avail = LoadShmRingHead(&s->shm->rx) - s->rx_tail;
        if (avail > SOCK_RING_SIZE)
            avail = SOCK_RING_SIZE;
        if (avail) {
            *len = avail < cap ? avail : cap;
            ReadShmRingAt(ring, SOCK_RING_SIZE, s->rx_tail, buf, *len);
            s->rx_tail += *len;
            PublishShmRingTail(&s->shm->rx, s->rx_tail);
            NotifyConnection(&g_netd);
            return ZUZU_OK;
        }
        if (eof)
            return ZUZU_OK;
        if (closed)
            return ClosedErr(s, ZUZU_OK);
        if (timeout == TIMEOUT_POLL)
            return ERR_TIMEOUT;
        TRY(Wait(timeout));
    }
}
