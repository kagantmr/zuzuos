/**
 * @file
 * @brief The name service.
 */

#include "rootsvc.h"
#include <malloc.h>
#include <proto/name.h>
#include <string.h>
#include <util/fnv1a.h>
#include <zuzu/handle.h>
#include <zuzu/zuzu.h>

#define NAME_BUCKETS 64u

/** @brief A registered service. */
typedef struct NameEntry {
    struct NameEntry *next; /**< Next entry in the bucket. */
    Handle port;            /**< The service's port. */
    char name[];            /**< Its name. */
} NameEntry;

static NameEntry *g_buckets[NAME_BUCKETS];

/** @brief The entry for @p name, or NULL. */
static NameEntry *Find(const char *name)
{
    NameEntry *e = g_buckets[HashFnv1a(name) % NAME_BUCKETS];
    while (e && strcmp(e->name, name) != 0)
        e = e->next;
    return e;
}

/** @brief Whether the request's name is terminated and not empty. */
static bool NameOk(const NameRequest *req)
{
    size_t len = strnlen(req->name, sizeof(req->name));
    return len > 0 && len < sizeof(req->name);
}

Err NameAdd(const char *name, Handle *port)
{
    NameEntry *e = Find(name);
    if (e) {
        if (IsHandleAlive(e->port))
            return ERR_DUPLICATE;
        CloseHandle(&e->port);
    } else {
        size_t size = strlen(name) + 1;
        e = malloc(sizeof(*e) + size);
        if (!e)
            return ERR_NOMEM;
        memcpy(e->name, name, size);
        NameEntry **bucket = &g_buckets[HashFnv1a(name) % NAME_BUCKETS];
        e->next = *bucket;
        *bucket = e;
    }
    e->port = *port;
    *port = HANDLE_NONE;
    return ZUZU_OK;
}

static Err OpRegister(Request *r, const void *msg)
{
    const NameRequest *req = msg;
    return NameOk(req) ? NameAdd(req->name, &r->grant) : ERR_BADARG;
}

static Err OpFind(Request *r, const void *msg)
{
    const NameRequest *req = msg;
    if (!NameOk(req))
        return ERR_BADARG;
    const NameEntry *e = Find(req->name);
    if (!e || !IsHandleAlive(e->port))
        return ERR_NOENT;
    return ReplyWithHandle(r, NULL, 0, e->port, PERM_SEND);
}

static const Op g_ops[] = {
    {NAME_REGISTER, sizeof(NameRequest), OP_HANDLE, OpRegister},
    {NAME_FIND, sizeof(NameRequest), 0, OpFind},
};

Err NamesStart(Loop *loop)
{
    static Server server;
    static const Handle port = NAME_PORT;
    return StartServer(&server, loop,
                       &(ServerSpec){.port = &port, .ops = g_ops, .op_count = OP_COUNT(g_ops)});
}
