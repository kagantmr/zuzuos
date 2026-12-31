/**
 * @file
 * @brief NetSurf's http: and https: fetcher on zuzuOS sockets: HTTP/1.0 GET and POST.
 *
 * Each fetch walks resolve, connect, handshake (https: only), send, headers and body from the
 * fetcher's poll. Connecting waits up to CONNECT_WAIT_MS inside the poll; every other step reads
 * or writes only what is ready.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <libwapcaplet/libwapcaplet.h>

#include "content/fetch.h"
#include "content/fetchers.h"
#include "content/urldb.h"
#include "utils/corestrings.h"
#include "utils/messages.h"
#include "utils/nsurl.h"
#include "utils/ring.h"
#include "utils/useragent.h"

#include <net/socket.h>
#include <tls/tls.h>
#include <zuzu/uptime.h>

#include "zuzu_netsurf.h"

#define CONNECT_WAIT_MS 5000U
#define IDLE_LIMIT_MS 30000U
#define HEADER_MAX 32768U
#define READ_CHUNK 4096U
#define READS_PER_POLL 16U
#define MULTIPART_BOUNDARY "----zuzuOSNetSurfBoundary7f3a"

typedef enum {
    ST_RESOLVE,
    ST_CONNECT,
    ST_HANDSHAKE,
    ST_SEND,
    ST_HEADERS,
    ST_BODY,
    ST_FINISHED,
} State;

typedef enum {
    CHUNK_SIZE,
    CHUNK_DATA,
    CHUNK_DATA_END,
    CHUNK_TRAILER,
    CHUNK_DONE,
} ChunkState;

typedef struct HttpFetch {
    struct fetch *parent;
    nsurl *url;
    char *host;
    uint16_t port;
    uint32_t ip;
    bool only_2xx;
    bool is_post;

    char *request;
    size_t request_len;
    size_t request_sent;

    int sock;
    bool secure;
    TlsConn *tls;
    char tls_error[200];
    State state;
    bool started;
    bool aborted;
    bool locked;
    uint64_t last_progress;

    char *head;
    size_t head_len;
    long code;
    char *location;
    bool chunked;
    long long left;

    ChunkState chunk;
    size_t chunk_left;
    char chunk_line[24];
    size_t chunk_line_len;

    struct HttpFetch *r_next;
    struct HttpFetch *r_prev;
} HttpFetch;

static HttpFetch *g_ring;

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
    bool failed;
} Buf;

static void Put(Buf *b, const char *s, size_t n)
{
    if (b->failed)
        return;
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 512;
        while (cap < b->len + n + 1)
            cap *= 2;
        char *p = realloc(b->buf, cap);
        if (!p) {
            b->failed = true;
            return;
        }
        b->buf = p;
        b->cap = cap;
    }
    memcpy(b->buf + b->len, s, n);
    b->len += n;
    b->buf[b->len] = '\0';
}

static void PutStr(Buf *b, const char *s) { Put(b, s, strlen(s)); }

static void PutLine(Buf *b, const char *name, const char *value)
{
    PutStr(b, name);
    PutStr(b, ": ");
    PutStr(b, value);
    PutStr(b, "\r\n");
}

static void Multipart(Buf *body, const struct fetch_multipart_data *part)
{
    for (; part; part = part->next) {
        PutStr(body, "--" MULTIPART_BOUNDARY "\r\nContent-Disposition: form-data; name=\"");
        PutStr(body, part->name);
        if (part->file) {
            PutStr(body, "\"; filename=\"");
            PutStr(body, part->value);
        }
        PutStr(body, "\"\r\n\r\n");
        if (!part->file)
            PutStr(body, part->value);
        PutStr(body, "\r\n");
    }
    PutStr(body, "--" MULTIPART_BOUNDARY "--\r\n");
}

static bool BuildRequest(HttpFetch *f, const char *post_urlenc,
                         const struct fetch_multipart_data *post_multipart, const char **headers)
{
    char *target = NULL;
    size_t target_len = 0;
    if (nsurl_get(f->url, NSURL_PATH | NSURL_QUERY, &target, &target_len) != NSERROR_OK)
        return false;

    Buf body = {0};
    const char *type = NULL;
    if (post_urlenc) {
        PutStr(&body, post_urlenc);
        type = "application/x-www-form-urlencoded";
    } else if (post_multipart) {
        Multipart(&body, post_multipart);
        type = "multipart/form-data; boundary=" MULTIPART_BOUNDARY;
    }
    f->is_post = type != NULL;

    Buf r = {0};
    PutStr(&r, f->is_post ? "POST " : "GET ");
    PutStr(&r, target_len ? target : "/");
    PutStr(&r, " HTTP/1.0\r\n");
    free(target);

    char host[300];
    if (f->port == (f->secure ? 443 : 80))
        snprintf(host, sizeof(host), "%s", f->host);
    else
        snprintf(host, sizeof(host), "%s:%u", f->host, f->port);
    PutLine(&r, "Host", host);
    PutLine(&r, "User-Agent", user_agent_string());
    PutLine(&r, "Connection", "close");
    for (size_t i = 0; headers && headers[i]; i++) {
        PutStr(&r, headers[i]);
        PutStr(&r, "\r\n");
    }
    char *cookie = urldb_get_cookie(f->url, true);
    if (cookie) {
        PutLine(&r, "Cookie", cookie);
        free(cookie);
    }
    if (type) {
        char len[24];
        snprintf(len, sizeof(len), "%zu", body.len);
        PutLine(&r, "Content-Type", type);
        PutLine(&r, "Content-Length", len);
    }
    PutStr(&r, "\r\n");
    if (body.len)
        Put(&r, body.buf, body.len);
    bool ok = !r.failed && !body.failed;
    free(body.buf);
    if (!ok) {
        free(r.buf);
        return false;
    }
    f->request = r.buf;
    f->request_len = r.len;
    return true;
}

static bool Send(HttpFetch *f, const fetch_msg *msg)
{
    f->locked = true;
    fetch_send_callback(msg, f->parent);
    f->locked = false;
    return !f->aborted;
}

static bool Fail(HttpFetch *f, const char *why)
{
    fetch_msg msg = {.type = FETCH_ERROR};
    msg.data.error = why;
    Send(f, &msg);
    f->state = ST_FINISHED;
    return false;
}

static bool Data(HttpFetch *f, const uint8_t *buf, size_t len)
{
    if (len == 0)
        return true;
    fetch_msg msg = {.type = FETCH_DATA};
    msg.data.header_or_data.buf = buf;
    msg.data.header_or_data.len = len;
    return Send(f, &msg);
}

static bool Finish(HttpFetch *f)
{
    fetch_msg msg = {.type = FETCH_FINISHED};
    Send(f, &msg);
    f->state = ST_FINISHED;
    return false;
}

static char *Trim(char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
        *--e = '\0';
    return s;
}

static bool Headers(HttpFetch *f, char *head)
{
    char *line = head;
    char *next = strchr(line, '\n');
    if (next)
        *next++ = '\0';
    int code = 0;
    if (sscanf(line, "HTTP/%*u.%*u %d", &code) != 1)
        return Fail(f, "Bad HTTP response");
    f->code = code;
    fetch_set_http_code(f->parent, code);

    for (line = next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next)
            *next++ = '\0';
        size_t n = strlen(line);
        if (n && line[n - 1] == '\r')
            line[--n] = '\0';
        if (n == 0)
            break;

        fetch_msg msg = {.type = FETCH_HEADER};
        msg.data.header_or_data.buf = (const uint8_t *)line;
        msg.data.header_or_data.len = n;
        if (!Send(f, &msg))
            return false;

        char *colon = strchr(line, ':');
        if (!colon)
            continue;
        *colon = '\0';
        char *value = Trim(colon + 1);
        if (strcasecmp(line, "Location") == 0) {
            free(f->location);
            f->location = strdup(value);
        } else if (strcasecmp(line, "Content-Length") == 0) {
            f->left = atoll(value);
        } else if (strcasecmp(line, "Transfer-Encoding") == 0) {
            f->chunked = strcasecmp(value, "chunked") == 0;
        } else if (strcasecmp(line, "Set-Cookie") == 0) {
            fetch_set_cookie(f->parent, value);
        }
    }

    fetch_msg msg = {0};
    if (code == 304 && !f->is_post) {
        msg.type = FETCH_NOTMODIFIED;
        Send(f, &msg);
        f->state = ST_FINISHED;
        return false;
    }
    if (code >= 300 && code < 400 && f->location) {
        msg.type = FETCH_REDIRECT;
        msg.data.redirect = f->location;
        Send(f, &msg);
        f->state = ST_FINISHED;
        return false;
    }
    if (f->only_2xx && (code < 200 || code > 299))
        return Fail(f, messages_get("Not2xx"));
    if (f->chunked)
        f->left = -1;
    f->state = ST_BODY;
    return true;
}

static bool Chunked(HttpFetch *f, const uint8_t *p, size_t n)
{
    while (n > 0) {
        switch (f->chunk) {
        case CHUNK_SIZE:
        case CHUNK_DATA_END:
        case CHUNK_TRAILER: {
            char c = (char)*p++;
            n--;
            if (c != '\n') {
                if (f->chunk_line_len + 1 < sizeof(f->chunk_line))
                    f->chunk_line[f->chunk_line_len++] = c;
                continue;
            }
            f->chunk_line[f->chunk_line_len] = '\0';
            f->chunk_line_len = 0;
            if (f->chunk == CHUNK_DATA_END) {
                f->chunk = CHUNK_SIZE;
            } else if (f->chunk == CHUNK_TRAILER) {
                if (f->chunk_line[0] == '\r' || f->chunk_line[0] == '\0')
                    f->chunk = CHUNK_DONE;
            } else {
                f->chunk_left = strtoul(f->chunk_line, NULL, 16);
                f->chunk = f->chunk_left ? CHUNK_DATA : CHUNK_TRAILER;
            }
            break;
        }
        case CHUNK_DATA: {
            size_t take = n < f->chunk_left ? n : f->chunk_left;
            if (!Data(f, p, take))
                return false;
            p += take;
            n -= take;
            f->chunk_left -= take;
            if (f->chunk_left == 0)
                f->chunk = CHUNK_DATA_END;
            break;
        }
        case CHUNK_DONE:
            return true;
        }
    }
    return true;
}

static bool Body(HttpFetch *f, const uint8_t *p, size_t n)
{
    if (f->chunked)
        return Chunked(f, p, n);
    if (f->left >= 0 && (long long)n > f->left)
        n = (size_t)f->left;
    if (!Data(f, p, n))
        return false;
    if (f->left >= 0)
        f->left -= (long long)n;
    return true;
}

static bool BodyDone(const HttpFetch *f)
{
    return f->chunked ? f->chunk == CHUNK_DONE : f->left == 0;
}

static bool Received(HttpFetch *f, const uint8_t *p, size_t n)
{
    if (f->state == ST_BODY)
        return Body(f, p, n);

    char *grown = realloc(f->head, f->head_len + n + 1);
    if (!grown)
        return Fail(f, "Out of memory");
    f->head = grown;
    memcpy(f->head + f->head_len, p, n);
    f->head_len += n;
    f->head[f->head_len] = '\0';

    char *end = strstr(f->head, "\r\n\r\n");
    size_t sep = 4;
    if (!end) {
        end = strstr(f->head, "\n\n");
        sep = 2;
    }
    if (!end)
        return f->head_len < HEADER_MAX ? true : Fail(f, "HTTP headers too long");

    size_t head_end = (size_t)(end - f->head) + sep;
    size_t rest = f->head_len - head_end;
    char *head = f->head;
    f->head = NULL;
    f->head_len = 0;
    head[head_end - sep] = '\0';
    bool more = Headers(f, head);
    if (more && rest)
        more = Body(f, (const uint8_t *)head + head_end, rest);
    free(head);
    return more;
}

static bool FailTls(HttpFetch *f)
{
    snprintf(f->tls_error, sizeof(f->tls_error), "%s", GetTlsErrorText(f->tls));
    return Fail(f, f->tls_error);
}

static int ConnSend(HttpFetch *f, const void *buf, size_t len)
{
    if (!f->tls) {
        Err rc = SendSocket(f->sock, buf, (uint32_t)len);
        return rc == ZUZU_OK ? (int)len : rc;
    }
    int n = SendTls(f->tls, buf, len);
    return n == ERR_TIMEOUT ? 0 : n;
}

static int ConnRecv(HttpFetch *f, void *buf, size_t cap)
{
    if (f->tls)
        return RecvTls(f->tls, buf, cap);
    uint32_t n;
    Err rc = RecvSocket(f->sock, buf, (uint32_t)cap, &n, TIMEOUT_POLL);
    return rc == ZUZU_OK ? (int)n : rc;
}

static bool Step(HttpFetch *f)
{
    uint64_t now = GetUptimeMs();
    switch (f->state) {
    case ST_RESOLVE:
        switch (ResolverLookup(f->host, &f->ip)) {
        case RESOLVE_DONE:
            f->state = ST_CONNECT;
            return true;
        case RESOLVE_PENDING:
            return true;
        case RESOLVE_FAILED:
        default:
            return Fail(f, "Could not find that host name");
        }

    case ST_CONNECT:
        if (OpenSocket(SOCK_KIND_TCP, &f->sock) != ZUZU_OK)
            return Fail(f, "Could not open a network socket");
        if (ConnectSocket(f->sock, f->ip, f->port, CONNECT_WAIT_MS) != ZUZU_OK)
            return Fail(f, "Could not connect to the server");
        f->state = ST_SEND;
        if (f->secure) {
            const char *why;
            f->tls = OpenTls(f->sock, f->host, &why);
            if (!f->tls)
                return Fail(f, why);
            f->state = ST_HANDSHAKE;
        }
        f->last_progress = GetUptimeMs();
        return true;

    case ST_HANDSHAKE: {
        Err rc = HandshakeTls(f->tls);
        if (rc == ERR_TIMEOUT)
            return now - f->last_progress > IDLE_LIMIT_MS ? Fail(f, "The server stopped responding")
                                                          : true;
        if (rc != ZUZU_OK)
            return FailTls(f);
        f->state = ST_SEND;
        f->last_progress = now;
        return true;
    }

    case ST_SEND: {
        int n = ConnSend(f, f->request + f->request_sent, f->request_len - f->request_sent);
        if (n < 0)
            return Fail(f, "The connection failed while sending");
        f->request_sent += (size_t)n;
        if (f->request_sent == f->request_len)
            f->state = ST_HEADERS;
        f->last_progress = now;
        return true;
    }

    case ST_HEADERS:
    case ST_BODY: {
        uint8_t buf[READ_CHUNK];
        for (uint32_t i = 0; i < READS_PER_POLL; i++) {
            int n = ConnRecv(f, buf, sizeof(buf));
            if (n == ERR_TIMEOUT)
                break;
            if (n < 0)
                return f->state == ST_BODY && f->left < 0 && !f->chunked
                           ? Finish(f)
                           : Fail(f, "The connection failed while receiving");
            if (n == 0) {
                if (f->state == ST_HEADERS)
                    return Fail(f, "The server closed the connection without answering");
                return Finish(f);
            }
            f->last_progress = now;
            if (!Received(f, buf, (size_t)n))
                return false;
            if (f->state == ST_BODY && BodyDone(f))
                return Finish(f);
        }
        if (now - f->last_progress > IDLE_LIMIT_MS)
            return Fail(f, "The server stopped responding");
        return true;
    }

    case ST_FINISHED:
    default:
        return false;
    }
}

static void Close(HttpFetch *f)
{
    CloseTls(f->tls);
    f->tls = NULL;
    if (f->sock >= 0) {
        CloseSocket(f->sock);
        f->sock = -1;
    }
}

static bool HttpInitialise(lwc_string *scheme)
{
    (void)scheme;
    return true;
}

static void HttpFinalise(lwc_string *scheme) { (void)scheme; }

static bool HttpAcceptable(const nsurl *url)
{
    (void)url;
    return true;
}

static void *HttpSetup(struct fetch *parent, nsurl *url, bool only_2xx, bool downgrade_tls,
                       const char *post_urlenc, const struct fetch_multipart_data *post_multipart,
                       const char **headers)
{
    (void)downgrade_tls;
    HttpFetch *f = calloc(1, sizeof(*f));
    if (!f)
        return NULL;
    f->parent = parent;
    f->url = nsurl_ref(url);
    f->only_2xx = only_2xx;
    f->sock = -1;
    f->left = -1;
    f->port = 80;
    f->state = ST_RESOLVE;

    lwc_string *scheme = nsurl_get_component(url, NSURL_SCHEME);
    if (scheme) {
        lwc_string_caseless_isequal(scheme, corestring_lwc_https, &f->secure);
        lwc_string_unref(scheme);
    }
    if (f->secure)
        f->port = 443;

    lwc_string *host = nsurl_get_component(url, NSURL_HOST);
    if (host) {
        f->host = strndup(lwc_string_data(host), lwc_string_length(host));
        lwc_string_unref(host);
    }
    lwc_string *port = nsurl_get_component(url, NSURL_PORT);
    if (port) {
        f->port = (uint16_t)atoi(lwc_string_data(port));
        lwc_string_unref(port);
    }
    if (!f->host || f->port == 0 || !BuildRequest(f, post_urlenc, post_multipart, headers)) {
        nsurl_unref(f->url);
        free(f->host);
        free(f);
        return NULL;
    }
    return f;
}

static bool HttpStart(void *handle)
{
    HttpFetch *f = handle;
    f->last_progress = GetUptimeMs();
    f->started = true;
    RING_INSERT(g_ring, f);
    return true;
}

static void HttpAbort(void *handle)
{
    HttpFetch *f = handle;
    f->aborted = true;
    Close(f);
    if (!f->started) {
        fetch_remove_from_queues(f->parent);
        fetch_free(f->parent);
    }
}

static void HttpFree(void *handle)
{
    HttpFetch *f = handle;
    Close(f);
    nsurl_unref(f->url);
    free(f->host);
    free(f->request);
    free(f->head);
    free(f->location);
    free(f);
}

static void HttpPoll(lwc_string *scheme)
{
    (void)scheme;
    ResolverPoll();

    HttpFetch *keep = NULL;
    while (g_ring) {
        HttpFetch *f = g_ring;
        RING_REMOVE(g_ring, f);
        if (f->locked) {
            RING_INSERT(keep, f);
            continue;
        }
        if (!f->aborted && Step(f)) {
            RING_INSERT(keep, f);
            continue;
        }
        Close(f);
        fetch_remove_from_queues(f->parent);
        fetch_free(f->parent);
    }
    g_ring = keep;
}

/**
 * @brief Registers the http: and https: fetcher with NetSurf; called from fetcher_init().
 *
 * @return NSERROR_OK, or why registering failed.
 */
nserror fetch_zuzu_http_register(void);

nserror fetch_zuzu_http_register(void)
{
    static const struct fetcher_operation_table k_ops = {
        .initialise = HttpInitialise,
        .acceptable = HttpAcceptable,
        .setup = HttpSetup,
        .start = HttpStart,
        .abort = HttpAbort,
        .free = HttpFree,
        .poll = HttpPoll,
        .finalise = HttpFinalise,
    };
    nserror rc = fetcher_add(lwc_string_ref(corestring_lwc_http), &k_ops);
    if (rc != NSERROR_OK)
        return rc;
    return fetcher_add(lwc_string_ref(corestring_lwc_https), &k_ops);
}
