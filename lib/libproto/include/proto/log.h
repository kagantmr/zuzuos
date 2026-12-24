/**
 * @file
 * @brief logsvc protocol: writing and reading the log.
 *
 * Each session (proto/session.h) is one pipe in shared memory: a PipeShm header page (zuzu/pipe.h),
 * then a ring whose size is a power of two. A writer sends LogWireHdr records through it; a reader
 * receives LogEntryHdr records. Both doorbells are used.
 */

#ifndef PROTO_LOG_H
#define PROTO_LOG_H

#include <proto/session.h>

/** @brief Service name of logsvc. */
#define LOG_SERVICE "/svc/log"

/** @brief Set the caller's own source's least level: LogLevelRequest in, ProtoReply out. */
#define LOG_SETLEVEL PROTO_OP(PROTO_LOG, 1)
/** @brief Read counters: ProtoRequest in, LogStatsReply out. Needs no session. */
#define LOG_STATS PROTO_OP(PROTO_LOG, 2)
/**
 * @brief Take the admin port: ProtoRequest in, ProtoReply and the port out. Needs no session.
 *
 * Only the first caller gets it; the others get ERR_BUSY. It takes LOG_CRASH, and LOG_SETLEVEL for
 * any source.
 */
#define LOG_CLAIM PROTO_OP(PROTO_LOG, 3)
/** @brief Store a record debug output cannot evict: LogCrashRequest in, ProtoReply out. */
#define LOG_CRASH PROTO_OP(PROTO_LOG, 4)

/** @brief Longest message in a record, in bytes. */
#define LOG_MSG_MAX 512
/** @brief Bytes in a source tag; a shorter one is padded with zeros. */
#define LOG_SOURCE_MAX 8
/** @brief Longest message in a LOG_CRASH request, in bytes. */
#define LOG_CRASH_MSG_MAX 200
/** @brief Highest level: a LogLevel is 0 to this. */
#define LOG_LEVEL_LAST 5u
/** @brief LogEntryHdr.client of a record that came through LOG_CRASH. */
#define LOG_CLIENT_CRASH 0xFFu

/** @brief Session kind: the client writes records. */
#define LOG_KIND_WRITER 1u
/** @brief Session kind: the client reads records. */
#define LOG_KIND_READER 2u
/** @brief Reader flag: after the last record, wait for new ones instead of ending. */
#define LOG_READ_FOLLOW (1u << 0)

/** @brief A session's SESSION_START request. */
typedef struct {
    uint32_t op;                 /**< SESSION_START. */
    uint32_t kind;               /**< LOG_KIND_WRITER or LOG_KIND_READER. */
    char source[LOG_SOURCE_MAX]; /**< Writer: tag of untagged records. Reader: only this tag. */
    uint32_t from_seq;           /**< Reader: first sequence number wanted. */
    uint32_t flags;              /**< Reader: LOG_READ_* bits. */
    uint32_t min_level;          /**< Reader: skip records below this level. */
} LogStartRequest;
PROTO_REQUEST(LogStartRequest);

/** @brief A LOG_SETLEVEL request. */
typedef struct {
    uint32_t op;                 /**< LOG_SETLEVEL. */
    uint32_t level;              /**< Least level kept; 0 keeps everything. */
    char source[LOG_SOURCE_MAX]; /**< The source it applies to. */
} LogLevelRequest;
PROTO_REQUEST(LogLevelRequest);

/** @brief A LOG_STATS reply. */
typedef struct {
    Err status;         /**< ZUZU_OK, or an error code. */
    uint32_t sessions;  /**< Open sessions. */
    uint32_t next_seq;  /**< Sequence number the next record gets. */
    uint32_t records;   /**< Records kept now. */
    uint32_t dropped;   /**< Records that did not fit in their writer's pipe. */
    uint32_t malformed; /**< Times a writer's pipe held garbage. */
} LogStatsReply;
PROTO_REPLY(LogStatsReply);

/** @brief A LOG_CRASH request; send only the first @c length bytes of @c msg. */
typedef struct {
    uint32_t op;                 /**< LOG_CRASH. */
    uint8_t level;               /**< LogLevel. */
    uint8_t zero;                /**< 0. */
    uint16_t length;             /**< Length of @c msg. */
    char source[LOG_SOURCE_MAX]; /**< Who died. */
    char msg[LOG_CRASH_MSG_MAX]; /**< Message, not NUL-terminated. */
} LogCrashRequest;
PROTO_REQUEST(LogCrashRequest);

/** @brief Start of a record as a client writes it; the message follows. */
typedef struct {
    uint8_t level;               /**< LogLevel. */
    uint8_t zero;                /**< 0. */
    uint16_t length;             /**< Message bytes after the header. */
    char source[LOG_SOURCE_MAX]; /**< Tag: a hint, never trusted. */
} LogWireHdr;
PROTO_ASSERT(sizeof(LogWireHdr) == 12, "LogWireHdr layout");

/** @brief Start of a record as logsvc keeps it and a reader gets it; the message follows. */
typedef struct {
    uint64_t timestamp_us;       /**< Microseconds since boot, stamped by logsvc on receipt. */
    uint32_t seq;                /**< Counts up and wraps; compare with serial arithmetic. */
    uint16_t length;             /**< Message bytes after the header. */
    uint8_t level;               /**< LogLevel. */
    uint8_t client;              /**< Sending session, or LOG_CLIENT_CRASH; set by logsvc. */
    char source[LOG_SOURCE_MAX]; /**< Tag, made printable. */
} LogEntryHdr;
PROTO_ASSERT(sizeof(LogEntryHdr) == 24, "LogEntryHdr layout");

/** @brief Bytes a written record takes: header and message, padded to 4. */
#define LOG_WIRE_SIZE(len) (((sizeof(LogWireHdr) + (size_t)(len)) + 3u) & ~(size_t)3u)
/** @brief Bytes a kept or delivered record takes: header and message, padded to 8. */
#define LOG_ENTRY_SIZE(len) (((sizeof(LogEntryHdr) + (size_t)(len)) + 7u) & ~(size_t)7u)

#endif /* PROTO_LOG_H */
