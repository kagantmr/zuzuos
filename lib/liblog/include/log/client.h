/**
 * @file
 * @brief Writing and reading the log, through logsvc. Most programs want util/log.h instead.
 */

#ifndef LOG_CLIENT_H
#define LOG_CLIENT_H

#include <msg/client.h>
#include <proto/log.h>
#include <zuzu/pipe.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A session that writes records. */
typedef struct {
    Conn conn;    /**< The session. */
    Handle event; /**< Event logsvc signals. */
    PipeEnd pipe; /**< Pipe the records go through. */
} LogWriter;

/**
 * @brief Opens a writer, if logsvc is running.
 *
 * @param[out] w      Receives the writer.
 * @param[in]  source Tag for records written without one, or NULL.
 * @return ZUZU_OK, ERR_NOENT if logsvc is not running, or another error code.
 */
Err LogWriterOpen(LogWriter *w, const char *source);

/**
 * @brief Writes one record. Never waits.
 *
 * @param[in] w      Writer.
 * @param[in] level  A LogLevel.
 * @param[in] source Tag, or NULL for the writer's own.
 * @param[in] msg    Message; needs no NUL.
 * @param[in] len    Its length; cut to LOG_MSG_MAX.
 * @return ZUZU_OK, ERR_BUFFULL if the record was dropped, or ERR_DEAD if logsvc is gone.
 */
Err LogWriterPut(LogWriter *w, uint8_t level, const char *source, const char *msg, uint16_t len);

/**
 * @brief Closes a writer. Records already written are kept.
 *
 * @param[in,out] w Writer.
 */
void LogWriterClose(LogWriter *w);

/** @brief A session that reads records. */
typedef struct {
    Conn conn;    /**< The session. */
    Handle event; /**< Event logsvc signals. */
    PipeEnd pipe; /**< Pipe the records come through. */
} LogReader;

/** @brief What a reader wants. A zeroed spec asks for everything kept now. */
typedef struct {
    uint32_t from_seq;  /**< First sequence number. */
    uint8_t min_level;  /**< Skip records below this LogLevel. */
    const char *source; /**< Only this source tag, or NULL for any. */
    uint32_t flags;     /**< LOG_READ_* bits. */
} LogReaderSpec;

/**
 * @brief Opens a reader, if logsvc is running.
 *
 * @param[out] r    Receives the reader.
 * @param[in]  spec What to read.
 * @return ZUZU_OK, ERR_NOENT if logsvc is not running, or another error code.
 */
Err LogReaderOpen(LogReader *r, const LogReaderSpec *spec);

/**
 * @brief Reads the next record.
 *
 * @param[in]  r       Reader.
 * @param[out] h       Receives the record's header.
 * @param[out] msg     Receives the message, up to LOG_MSG_MAX bytes, without a NUL.
 * @param[in]  timeout Longest wait in milliseconds, TIMEOUT_POLL or TIMEOUT_INFINITE.
 * @return 1 for a record, 0 after the last one, ERR_TIMEOUT, ERR_DEAD if logsvc is gone, or
 *         another error code.
 */
int LogReaderNext(LogReader *r, LogEntryHdr *h, char *msg, Duration timeout);

/**
 * @brief Closes a reader.
 *
 * @param[in,out] r Reader.
 */
void LogReaderClose(LogReader *r);

/**
 * @brief Reads logsvc's counters.
 *
 * @param[out] out Receives them.
 * @return ZUZU_OK, ERR_NOENT if logsvc is not running, or another error code.
 */
Err LogGetStats(LogStatsReply *out);

/**
 * @brief Takes the admin port, which only the first caller gets. rootsvc does it at boot.
 *
 * @param[out] admin Receives the port, for the caller to drop.
 * @return ZUZU_OK, ERR_NOENT if logsvc is not running, ERR_BUSY if it was taken already, or another
 *         error code.
 */
Err LogAdminClaim(Handle *admin);

/**
 * @brief Records that a program died, where debug output cannot evict it.
 *
 * @param[in] admin  Port from LogAdminClaim().
 * @param[in] level  A LogLevel.
 * @param[in] source Who died, or NULL.
 * @param[in] msg    Message; needs no NUL.
 * @param[in] len    Its length; cut to LOG_CRASH_MSG_MAX.
 * @return ZUZU_OK, ERR_DEAD if logsvc is gone, or another error code.
 */
Err LogCrash(Handle admin, uint8_t level, const char *source, const char *msg, uint16_t len);

#ifdef __cplusplus
}
#endif

#endif /* LOG_CLIENT_H */
