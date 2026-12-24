/**
 * @file
 * @brief ttysvc protocol: terminals.
 *
 * A terminal is a named endpoint. Providers (UARTs, keyboards, displays) are its hardware side and
 * consumers (programs) use it. Each has a session (proto/session.h) with one TtyShm page and both
 * doorbells.
 *
 * The page holds three rings: @c up from the client to ttysvc, @c err likewise for a consumer's
 * errors, and @c down from ttysvc to the client. For a provider, up is what was typed and down is
 * what to show; for a consumer, up is its output and down its input.
 *
 * What any provider sends goes to the consumer in the foreground, and what a consumer writes goes
 * to every provider that takes output.
 */

#ifndef PROTO_TTY_H
#define PROTO_TTY_H

#include <proto/session.h>
#include <zuzu/pipe.h>
#include <zuzu/shm_ring.h>

/** @brief Service name of ttysvc. */
#define TTY_SERVICE "/svc/tty"

/** @brief Set a consumer's mode: TtyModeRequest in, ProtoReply out. */
#define TTY_SETMODE PROTO_OP(PROTO_TTY, 1)
/** @brief Read a consumer's mode: ProtoRequest in, TtyModeReply out. */
#define TTY_GETMODE PROTO_OP(PROTO_TTY, 2)
/** @brief Take the foreground (consumers): ProtoRequest in, ProtoReply out. */
#define TTY_FOCUS PROTO_OP(PROTO_TTY, 3)
/** @brief Set the terminal's size (providers): TtyWinszRequest in, ProtoReply out. */
#define TTY_SETWINSZ PROTO_OP(PROTO_TTY, 4)
/** @brief Read the terminal's size: ProtoRequest in, TtyWinszReply out. */
#define TTY_GETWINSZ PROTO_OP(PROTO_TTY, 5)

/** @brief Longest endpoint name, with its NUL. */
#define TTY_NAME_MAX 16
/** @brief Bytes in the @c up and @c down rings. */
#define TTY_RING_DATA_SIZE 1024u
/** @brief Bytes in the @c err ring. */
#define TTY_ERR_DATA_SIZE 512u

/** @brief Session kind: a program. */
#define TTY_KIND_CONSUMER 1u
/** @brief Session kind: a driver. */
#define TTY_KIND_PROVIDER 2u

/** @brief Provider flag: it sends input. */
#define TTY_DIR_IN (1u << 0)
/** @brief Provider flag: it takes output. */
#define TTY_DIR_OUT (1u << 1)
/** @brief Provider flags: both, as a UART. */
#define TTY_DIR_BOTH (TTY_DIR_IN | TTY_DIR_OUT)
/**
 * @brief Provider flag: programs reach this endpoint only by naming it, never as the default. For
 * terminals inside other programs, such as a window.
 */
#define TTY_EP_EXPLICIT (1u << 2)

/** @brief Mode: bytes pass through untouched. The default. */
#define TTY_MODE_RAW 0u
/** @brief Mode: input comes a line at a time, with editing (^H, DEL, ^U, ^W) and ^D as EOF. */
#define TTY_ICANON (1u << 0)
/** @brief Mode: typed characters are echoed. */
#define TTY_ECHO (1u << 1)
/** @brief Mode: ^C raises an interrupt (PipeCtl.intr_seq) instead of arriving as a byte. */
#define TTY_ISIG (1u << 2)
/** @brief Mode: a typed carriage return becomes a newline. */
#define TTY_ICRNL (1u << 3)
/** @brief Mode: output is processed; needed for TTY_ONLCR. */
#define TTY_OPOST (1u << 4)
/** @brief Mode: with TTY_OPOST, a newline in output becomes a carriage return and a newline. */
#define TTY_ONLCR (1u << 5)
/** @brief Mode: the usual line mode. Echo is separate. */
#define TTY_MODE_COOKED (TTY_ICANON | TTY_ISIG | TTY_ICRNL | TTY_OPOST | TTY_ONLCR)
/** @brief Every mode flag. */
#define TTY_MODE_ALL (TTY_MODE_COOKED | TTY_ECHO)

/** @brief A session's SESSION_START request. */
typedef struct {
    uint32_t op;             /**< SESSION_START. */
    uint32_t kind;           /**< TTY_KIND_CONSUMER or TTY_KIND_PROVIDER. */
    uint32_t flags;          /**< Provider: TTY_DIR_* bits and TTY_EP_EXPLICIT. Consumer: 0. */
    char name[TTY_NAME_MAX]; /**< Endpoint. Empty: any for a consumer, a new one for a provider. */
} TtyStartRequest;
PROTO_REQUEST(TtyStartRequest);

/** @brief The answer to a TtyStartRequest. */
typedef struct {
    Err status; /**< ZUZU_OK, ERR_NOENT if there is no such endpoint, or another error. */
    char name[TTY_NAME_MAX]; /**< Endpoint the session is on. */
} TtyStartReply;
PROTO_REPLY(TtyStartReply);

/** @brief A TTY_SETMODE request. */
typedef struct {
    uint32_t op;   /**< TTY_SETMODE. */
    uint32_t mode; /**< TTY_* mode bits. */
} TtyModeRequest;
PROTO_REQUEST(TtyModeRequest);

/** @brief A TTY_GETMODE reply. */
typedef struct {
    Err status;    /**< ZUZU_OK, or an error code. */
    uint32_t mode; /**< TTY_* mode bits. */
} TtyModeReply;
PROTO_REPLY(TtyModeReply);

/** @brief A TTY_SETWINSZ request. */
typedef struct {
    uint32_t op;   /**< TTY_SETWINSZ. */
    uint32_t cols; /**< Character columns. */
    uint32_t rows; /**< Character rows. */
} TtyWinszRequest;
PROTO_REQUEST(TtyWinszRequest);

/** @brief A TTY_GETWINSZ reply. */
typedef struct {
    Err status;    /**< ZUZU_OK, ERR_NOENT if no provider has set a size, or another error. */
    uint32_t cols; /**< Character columns. */
    uint32_t rows; /**< Character rows. */
} TtyWinszReply;
PROTO_REPLY(TtyWinszReply);

/** @brief Signals from ttysvc to a consumer. */
typedef struct {
    volatile uint32_t winch_seq; /**< Bumped when the terminal's size changes. */
} TtyCtl;

/** @brief The page a session shares with ttysvc. */
typedef struct {
    ShmRingHdr up_hdr;                     /**< Client to ttysvc. */
    uint8_t up_data[TTY_RING_DATA_SIZE];   /**< Its data. */
    ShmRingHdr down_hdr;                   /**< ttysvc to client. */
    uint8_t down_data[TTY_RING_DATA_SIZE]; /**< Its data. */
    ShmRingHdr err_hdr;                    /**< Client to ttysvc: a consumer's errors. */
    uint8_t err_data[TTY_ERR_DATA_SIZE];   /**< Its data. */
    PipeCtl up_ctl;                        /**< Control words of @c up as a pipe. */
    PipeCtl down_ctl;                      /**< Control words of @c down: ^D and ^C. */
    PipeCtl err_ctl;                       /**< Control words of @c err. */
    TtyCtl ctl;                            /**< Size changes. */
} TtyShm;
PROTO_ASSERT(sizeof(TtyShm) <= 4096, "TtyShm must fit in one page");

#endif /* PROTO_TTY_H */
