/**
 * @file
 * @brief Service side of sessions: per-client state, doorbells and shared memory.
 */

#ifndef MSG_SESSION_H
#define MSG_SESSION_H

#include <msg/server.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief One client's session. The caller is known by its handle, never by a number it sends. */
struct Session {
    Session *next;      /**< Next open session. */
    Server *server;     /**< Server it belongs to. */
    void *state;        /**< The service's own state, zeroed when the session opens. */
    Shm shm;            /**< Memory shared with the client, or empty. */
    Marker id;          /**< Marker on the client's handle. */
    Handle live;        /**< The client's port, watched for its death. */
    Handle bell;        /**< The client's event, or HANDLE_NONE. */
    uint32_t bell_bits; /**< Bits to signal on @c bell. */
    bool started;       /**< SESSION_START was accepted. */
    bool ended;         /**< It is about to be freed. */
};

/** @brief How a service's sessions work. */
struct SessionClass {
    size_t state_size; /**< Bytes of @c state per session. */
    uint32_t max;      /**< Most sessions open at once. */
    size_t shm_min;    /**< Least shared memory in bytes; above 0 makes it required. */
    size_t shm_max;    /**< Most shared memory in bytes; 0 for none. */

    uint32_t start_min_len; /**< Shorter SESSION_START requests are refused. */

    /**
     * @brief Handles SESSION_START like any op; an error ends the session. May be NULL.
     */
    OpFn on_start;

    /**
     * @brief Called when the client may have rung. May be called when it has not. May be NULL.
     */
    void (*on_bell)(Session *s);

    /**
     * @brief Called once when a started session closes or its client dies, before its memory and
     * handles are freed. May be NULL.
     */
    void (*on_close)(Session *s);
};

/**
 * @brief Rings the client's doorbell; does nothing if it has none.
 *
 * @param[in] s Session.
 * @return ZUZU_OK, or an error code.
 */
Err NotifySession(Session *s);

/**
 * @brief Ends a session from the service's side. It is freed once the current callback returns.
 *
 * @param[in] s Session.
 */
void EndSession(Session *s);

#ifdef __cplusplus
}
#endif

#endif /* MSG_SESSION_H */
