/**
 * @file
 * @brief Using services: finding them, calling them and opening sessions.
 */

#ifndef MSG_CLIENT_H
#define MSG_CLIENT_H

#include <loop/loop.h>
#include <proto/msg.h>
#include <stddef.h>
#include <stdint.h>
#include <zuzu/shm.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Finds a service by name, waiting for it to start.
 *
 * @param[in]  name    Service name.
 * @param[in]  timeout Longest wait in milliseconds, TIMEOUT_POLL or TIMEOUT_INFINITE.
 * @param[out] port    Receives its port, for the caller to drop.
 * @return ZUZU_OK, ERR_NOENT if it did not appear in time, or another error code.
 */
Err FindService(const char *name, Duration timeout, Handle *port);

/**
 * @brief Registers a service under a name.
 *
 * StartServer() does this for a server with a name. The name is free again once the program ends,
 * but only if it still holds @p port then: a port whose owner closed it early stays registered.
 *
 * @param[in] name Service name.
 * @param[in] port Its port; stays the caller's.
 * @return ZUZU_OK, ERR_DUPLICATE if a live service has the name, or another error code.
 */
Err RegisterService(const char *name, Handle port);

/** @brief A call with all its options. Fields left zero are not used. */
typedef struct {
    const void *req;     /**< Request, starting with its op. */
    uint32_t req_len;    /**< Its length in bytes. */
    void *rep;           /**< Buffer for the reply, or NULL to look at the status only. */
    uint32_t rep_size;   /**< Size of @c rep; longer replies are cut. */
    uint32_t rep_min;    /**< Shortest good reply; 0 means @c rep_size. */
    uint32_t rep_len;    /**< Set to the bytes written to @c rep. */
    const Handle *give;  /**< Handle to send a copy of, or NULL. */
    uint32_t give_perms; /**< PERM_* bits for that copy. */
    Handle *take;        /**< Receives the reply's handle, or NULL to close it. */
    Duration timeout;    /**< Longest wait in milliseconds; 0 waits forever. */
} CallSpec;

/**
 * @brief Calls a service.
 *
 * @param[in]     port Port to call.
 * @param[in,out] call What to send and where to put the reply.
 * @return The reply's status, ERR_MALFORMED if the reply is too short or lacks the handle
 *         @c take asks for, ERR_DEAD if the service is gone, or another error code.
 */
Err CallServiceEx(Handle port, CallSpec *call);

/**
 * @brief Calls a service with a request and a fixed-size reply.
 *
 * @param[in]  port     Port to call.
 * @param[in]  req      Request, starting with its op.
 * @param[in]  req_len  Its length in bytes.
 * @param[out] rep      Receives the reply; NULL to look at the status only.
 * @param[in]  rep_size Its size in bytes.
 * @return As CallServiceEx().
 */
Err CallService(Handle port, const void *req, uint32_t req_len, void *rep, uint32_t rep_size);

/** @brief The client's end of a session. A zeroed Conn is closed. */
typedef struct {
    bool open;          /**< The session is open. */
    Handle port;        /**< The session's own port, for CallService() and CallServiceEx(). */
    Shm shm;            /**< Memory shared with the service, or empty. */
    Handle live;        /**< Port the service watches to notice this program's death. */
    Handle bell;        /**< The service's event, or HANDLE_NONE. */
    uint32_t bell_bits; /**< Bits to signal on @c bell. */
    Loop *loop;         /**< Loop its doorbell is on, or NULL. */
    uint32_t loop_bit;  /**< Bit on that loop. */
} Conn;

/** @brief How to open a session. Fields left zero are not used. */
typedef struct {
    const char *service; /**< Service name. */
    Duration timeout;    /**< Longest wait for the service to start; 0 does not wait. */
    size_t shm_size;     /**< Shared memory to create, in bytes. */
    CallSpec *start;     /**< SESSION_START call with the service's arguments, or NULL. */

    Loop *loop;     /**< Loop to run @c on_bell on. */
    LoopFn on_bell; /**< Called when the service may have rung. */
    void *ctx;      /**< Its argument. */

    const Handle *event; /**< Without a loop: event the service signals. */
    EventWord event_bits; /**< Bits it signals on @c event. */
} ConnSpec;

/**
 * @brief Opens a session with a service.
 *
 * @param[out] conn Receives the session.
 * @param[in]  spec How to open it.
 * @return ZUZU_OK, ERR_NOENT if the service did not appear in time, or another error code;
 *         @p conn is closed on failure.
 */
Err OpenConnection(Conn *conn, const ConnSpec *spec);

/**
 * @brief Rings the service's doorbell.
 *
 * @param[in] conn Session.
 * @return ZUZU_OK, or an error code.
 */
Err NotifyConnection(const Conn *conn);

/**
 * @brief Ends a session and frees everything it holds. Safe on a closed one.
 *
 * @param[in,out] conn Session.
 */
void CloseConnection(Conn *conn);

#ifdef __cplusplus
}
#endif

#endif /* MSG_CLIENT_H */
