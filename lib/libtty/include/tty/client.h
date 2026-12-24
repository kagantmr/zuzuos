/**
 * @file
 * @brief Sessions with ttysvc, for drivers and programs. Most programs only need stdio.
 */

#ifndef TTY_CLIENT_H
#define TTY_CLIENT_H

#include <msg/client.h>
#include <proto/tty.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A session with ttysvc. A zeroed TtyConn is closed. */
typedef struct {
    Conn conn;               /**< The session. */
    TtyShm *shm;             /**< Its rings. */
    Handle event;            /**< Event ttysvc signals; the caller's. */
    uint32_t event_bits;     /**< Bits it signals. */
    char name[TTY_NAME_MAX]; /**< Endpoint the session is on. */
} TtyConn;

/** @brief How to open a session. Give a loop and a function, or an event and its bits. */
typedef struct {
    uint32_t kind;       /**< TTY_KIND_CONSUMER or TTY_KIND_PROVIDER. */
    const char *name;    /**< Endpoint, or NULL for the default one. */
    uint32_t flags;      /**< Provider: TTY_DIR_* bits and TTY_EP_EXPLICIT. */
    Duration timeout;    /**< Longest wait for ttysvc to start; 0 does not wait. */
    Loop *loop;          /**< Loop to run @c on_bell on, or NULL. */
    LoopFn on_bell;      /**< Called when a ring may have data or room. */
    void *ctx;           /**< Its argument. */
    Handle event;        /**< Without a loop: event ttysvc signals. */
    uint32_t event_bits; /**< Bits it signals on @c event. */
} TtySpec;

/**
 * @brief Opens a session.
 *
 * @param[out] c    Receives the session.
 * @param[in]  spec How to open it.
 * @return ZUZU_OK, ERR_NOENT if ttysvc or the endpoint does not exist yet, ERR_BUSY if the endpoint
 *         has its most providers, or another error code.
 */
Err OpenTty(TtyConn *c, const TtySpec *spec);

/**
 * @brief Tells ttysvc that a ring was written or read.
 *
 * @param[in] c Session.
 * @return ZUZU_OK, or an error code.
 */
Err NotifyTty(const TtyConn *c);

/**
 * @brief Sets a consumer's mode.
 *
 * @param[in] c    Session.
 * @param[in] mode TTY_* mode bits.
 * @return ZUZU_OK, or an error code.
 */
Err SetTtyMode(const TtyConn *c, uint32_t mode);

/**
 * @brief Reads a consumer's mode.
 *
 * @param[in]  c    Session.
 * @param[out] mode Receives the TTY_* mode bits.
 * @return ZUZU_OK, or an error code.
 */
Err GetTtyMode(const TtyConn *c, uint32_t *mode);

/**
 * @brief Makes a consumer the one that gets the terminal's input.
 *
 * @param[in] c Session.
 * @return ZUZU_OK, or an error code.
 */
Err FocusTty(const TtyConn *c);

/**
 * @brief Sets the terminal's size, for providers.
 *
 * @param[in] c    Session.
 * @param[in] cols Character columns.
 * @param[in] rows Character rows.
 * @return ZUZU_OK, or an error code.
 */
Err SetTtyWinsz(const TtyConn *c, uint32_t cols, uint32_t rows);

/**
 * @brief Reads the terminal's size.
 *
 * @param[in]  c    Session.
 * @param[out] cols Receives the character columns.
 * @param[out] rows Receives the character rows.
 * @return ZUZU_OK, ERR_NOENT if no provider has set a size, or another error code.
 */
Err GetTtyWinsz(const TtyConn *c, uint32_t *cols, uint32_t *rows);

/**
 * @brief Makes the three pipe ends of a consumer opened with an event.
 *
 * They borrow the session's page, so they end with it.
 *
 * @param[in]  c   Session.
 * @param[out] in  Receives the reader of its input.
 * @param[out] out Receives the writer of its output.
 * @param[out] err Receives the writer of its errors.
 */
void GetTtyPipes(const TtyConn *c, PipeEnd *in, PipeEnd *out, PipeEnd *err);

/**
 * @brief Closes a session. Safe on a closed one.
 *
 * @param[in,out] c Session.
 */
void CloseTty(TtyConn *c);

#ifdef __cplusplus
}
#endif

#endif /* TTY_CLIENT_H */
