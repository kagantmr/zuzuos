/**
 * @file
 * @brief State shared by ttysvc's sources.
 */

#ifndef TTYSVC_H
#define TTYSVC_H

#include <msg/session.h>
#include <proto/tty.h>
#include <stdbool.h>

/** @brief Most providers of one endpoint. */
#define MAX_PROVIDERS 4
/** @brief Longest line that can be edited. */
#define LINE_MAX_LEN 256

typedef struct Endpoint Endpoint;

/** @brief A session's state. */
typedef struct {
    Session *session;   /**< The session. */
    TtyShm *shm;        /**< Its page. */
    Endpoint *endpoint; /**< Endpoint it is on. */
    bool provider;      /**< It is a provider. */
    uint32_t dir;       /**< Provider: TTY_DIR_* bits. */
    bool wants_input;   /**< Consumer: it has asked for the foreground. */
    uint32_t order;     /**< Counts up with every session; older ones get the foreground first. */
    bool dirty;         /**< Ring the client after this pass. */
    uint32_t up_tail;   /**< Our index in the up ring. */
    uint32_t err_tail;  /**< Our index in the err ring. */
    uint32_t down_head; /**< Our index in the down ring. */
    uint32_t eof_seq;   /**< ^Ds sent. */
    uint32_t mode;      /**< Consumer: TTY_* mode bits. */
    char line[LINE_MAX_LEN]; /**< Consumer: the line being edited. */
    uint32_t line_len;       /**< Its length. */
} Tty;

/** @brief A terminal. */
struct Endpoint {
    bool in_use;                   /**< The entry is taken. */
    char name[TTY_NAME_MAX];       /**< Its name. */
    Tty *providers[MAX_PROVIDERS]; /**< Its providers; NULL for an empty entry. */
    Tty *fg;                       /**< Consumer that gets the input, or NULL. */
    uint32_t cols;                 /**< Columns, or 0 while unknown. */
    uint32_t rows;                 /**< Rows, or 0 while unknown. */
    bool explicit_only;            /**< Never picked as the default. */
};

/**
 * @brief Walks the consumers of an endpoint.
 *
 * @param[in] ep   Endpoint.
 * @param[in] prev The last one returned, or NULL to start.
 * @return The next one, or NULL.
 */
Tty *NextConsumer(const Endpoint *ep, const Tty *prev);

/**
 * @brief Whether an endpoint has a provider that takes output.
 *
 * @param[in] ep Endpoint.
 * @return true if it has one.
 */
bool HasOutput(const Endpoint *ep);

/**
 * @brief Passes what a provider sent to the foreground consumer.
 *
 * @param[in] p  Provider.
 * @param[in] f  Foreground consumer, or NULL.
 * @param[in] ep Their endpoint.
 */
void RouteInbound(Tty *p, Tty *f, const Endpoint *ep);

/**
 * @brief Passes what a consumer wrote to the providers.
 *
 * @param[in] f  Consumer.
 * @param[in] ep Its endpoint.
 */
void RouteOutbound(Tty *f, const Endpoint *ep);

#endif /* TTYSVC_H */
