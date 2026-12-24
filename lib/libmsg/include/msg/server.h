/**
 * @file
 * @brief Serving calls: a named port, a table of ops, and replies.
 */

#ifndef MSG_SERVER_H
#define MSG_SERVER_H

#include <loop/loop.h>
#include <proto/msg.h>
#include <stdbool.h>
#include <stdint.h>
#include <zuzu/shm.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Server Server;
typedef struct Session Session;
typedef struct SessionClass SessionClass;

/** @brief A call being handled. */
typedef struct {
    Server *server;   /**< Server that received it. */
    Session *session; /**< The caller's session, or NULL if it came on the public port. */
    Marker sender;    /**< Marker on the handle the call came through. */
    uint32_t op;      /**< The op. */
    uint32_t len;     /**< Request length in bytes. */
    Handle grant;     /**< Handle sent along, or HANDLE_NONE. */
    bool answered;    /**< A reply was sent, or the call was deferred. */
} Request;

/**
 * @brief Handles one op.
 *
 * If it returns without replying or deferring, the caller gets the returned value as the status.
 * A handle sent along is closed afterwards unless TakeRequestHandle() took it.
 *
 * @param[in] r   The call.
 * @param[in] msg A copy of the request, at least as long as the op table says.
 * @return ZUZU_OK, or an error code.
 */
typedef Err (*OpFn)(Request *r, const void *msg);

/** @brief Refuse the op outside a session, with ERR_NOTCONN. */
#define OP_SESSION (1u << 0)
/** @brief Refuse the op without a handle, with ERR_BADARG. */
#define OP_HANDLE (1u << 1)

/** @brief One entry of a server's op table. */
typedef struct {
    uint32_t op;      /**< The op. */
    uint32_t min_len; /**< Shorter requests are refused with ERR_BADARG. */
    uint32_t flags;   /**< OP_SESSION and OP_HANDLE bits. */
    OpFn fn;          /**< Its handler. */
} Op;

/** @brief What a server serves. */
typedef struct {
    const char *name;             /**< Name to register, or NULL to stay unregistered. */
    const Op *ops;                /**< Op table; must outlive the server. */
    uint32_t op_count;            /**< Entries in @c ops. */
    const SessionClass *sessions; /**< How sessions work, or NULL for a service without them. */
    const Handle *port;           /**< Port to serve and take over, or NULL to create one. */
    void *ctx;                    /**< Free for the service's own use. */
} ServerSpec;

/** @brief Number of entries in the op table @p table, for ServerSpec.op_count. */
#define OP_COUNT(table) ((uint32_t)(sizeof(table) / sizeof((table)[0])))

/** @brief A running server. */
struct Server {
    Loop *loop;         /**< Loop it runs on. */
    Handle port;        /**< Its public port. */
    ServerSpec spec;    /**< What it serves. */
    Session *sessions;  /**< Open sessions. */
    uint32_t open;      /**< Number of open sessions. */
    uint32_t next_id;   /**< Next session's marker. */
    uint32_t bell_bit;  /**< Bit clients signal. */
    uint32_t death_bit; /**< Bit raised when a client dies. */
    LoopTimer reaper;   /**< Frees ended sessions. */
};

/**
 * @brief Serves a port on a loop and registers its name.
 *
 * Unknown ops are answered with ERR_NOSYS.
 *
 * @param[out] server Server to start; must stay valid while the loop runs.
 * @param[in]  loop   Loop to run on.
 * @param[in]  spec   What to serve; copied.
 * @return ZUZU_OK, ERR_DUPLICATE if the name is taken, or another error code.
 */
Err StartServer(Server *server, Loop *loop, const ServerSpec *spec);

/**
 * @brief Takes ownership of the handle sent with a call.
 *
 * @param[in]  r   The call.
 * @param[out] out Receives the handle.
 * @return ZUZU_OK, or ERR_BADARG if there is none.
 */
Err TakeRequestHandle(Request *r, Handle *out);

/**
 * @brief Replies with a message.
 *
 * @param[in] r   The call.
 * @param[in] rep Reply, starting with its status.
 * @param[in] len Its length in bytes.
 * @return ZUZU_OK, or an error code.
 */
Err ReplyMessage(Request *r, const void *rep, uint32_t len);

/**
 * @brief Replies with a message and a copy of a handle.
 *
 * @param[in] r     The call.
 * @param[in] rep   Reply starting with its status, or NULL for a bare ZUZU_OK.
 * @param[in] len   Its length in bytes.
 * @param[in] h     Handle to copy; stays the caller's.
 * @param[in] perms PERM_* bits for the copy.
 * @return ZUZU_OK, or an error code.
 */
Err ReplyWithHandle(Request *r, const void *rep, uint32_t len, Handle h, uint32_t perms);

/** @brief A call to answer later. */
typedef struct {
    Ticket ticket; /**< The kernel's name for the call. */
    bool waiting;  /**< The caller still waits for an answer. */
} Deferred;

/**
 * @brief Puts off answering a call, so the server can take others.
 *
 * @param[in]  r   The call.
 * @param[out] out Receives the call, to answer with ReplyDeferred().
 * @return ZUZU_OK, ERR_NOMEM if too many calls are waiting, or another error code.
 */
Err DeferRequest(Request *r, Deferred *out);

/**
 * @brief Answers a deferred call.
 *
 * @param[in,out] d   The call; no longer waiting afterwards.
 * @param[in]     rep Reply, starting with its status.
 * @param[in]     len Its length in bytes.
 * @return ZUZU_OK, ERR_DEAD if the caller is gone, or another error code.
 */
Err ReplyDeferred(Deferred *d, const void *rep, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* MSG_SERVER_H */
