#ifndef ZUZU_FSD_CLIENT_H
#define ZUZU_FSD_CLIENT_H

/**
 * @file
 * @brief Files and directories, through fsd.
 */

#include <msg/client.h>
#include <proto/fs.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A session with fsd. A zeroed FsdConn is not connected. */
typedef struct {
    Conn conn;     /**< The session. */
    uint8_t *buf;  /**< Its shared memory. */
    uint32_t size; /**< Size of @c buf in bytes: the most one read or write moves. */
    bool ready;    /**< Whether it is connected. */
} FsdConn;

/**
 * @brief Connects to fsd if it is running. Does nothing if @p c is connected already.
 *
 * @param[in,out] c         Connection.
 * @param[in]     want_size Shared memory in bytes, brought into FSD_SHM_MIN to FSD_SHM_MAX.
 * @return ZUZU_OK, ERR_NOENT if fsd is not running, or another error code.
 */
Err ConnectFs(FsdConn *c, uint32_t want_size);

/**
 * @brief ConnectFs(), waiting for fsd to start.
 *
 * @param[in,out] c         Connection.
 * @param[in]     want_size As for ConnectFs().
 * @param[in]     timeout   Longest wait in milliseconds.
 * @return As ConnectFs().
 */
Err ConnectFsWait(FsdConn *c, uint32_t want_size, Duration timeout);

/**
 * @brief Disconnects; fsd closes the files still open. Safe on an unconnected FsdConn.
 *
 * @param[in,out] c Connection.
 */
void DisconnectFs(FsdConn *c);

/**
 * @brief Opens a file by path.
 *
 * @param[in,out] c An attached connection.
 * @param[in] path Path to open.
 * @param[in] mode FSD_MODE_* flags.
 * @param[out] fd Receives the opened file descriptor on success.
 * @return ZUZU_OK, or an error code.
 */
Err OpenFile(FsdConn *c, const char *path, uint32_t mode, uint32_t *fd);

/**
 * @brief Closes a file descriptor previously returned by OpenFile().
 *
 * @param[in,out] c An attached connection.
 * @param[in] fd The file descriptor to close.
 * @return ZUZU_OK, or an error code.
 */
Err CloseFile(FsdConn *c, uint32_t fd);

/**
 * @brief Reads up to @p count bytes from @p fd into @p dst.
 *
 * @param[in,out] c An attached connection.
 * @param[in] fd The file descriptor to read from.
 * @param[out] dst Destination buffer; may be NULL to discard the data.
 * @param[in] count Maximum number of bytes to read.
 * @param[out] got Receives the number of bytes actually read.
 * @return ZUZU_OK, or an error code.
 */
Err ReadFile(FsdConn *c, uint32_t fd, void *dst, uint32_t count, uint32_t *got);

/**
 * @brief Reads up to @p count bytes from @p fd straight into a shm object, at byte offset
 * @p obj_off, with no copy through the session buffer.
 *
 * @param[in,out] c An attached connection.
 * @param[in] fd The file descriptor to read from.
 * @param[in] obj A memory object you own; fsd gets a PERM_MAP | PERM_WRITE copy for the call.
 * @param[in] obj_off Byte offset into the object where the data goes.
 * @param[in] count Maximum number of bytes to read; obj_off + count must fit in the object.
 * @param[out] got Receives the number of bytes actually read.
 * @return ZUZU_OK, or an error code.
 */
Err ReadFileToMem(FsdConn *c, uint32_t fd, Handle obj, uint32_t obj_off, uint32_t count,
                  uint32_t *got);

/**
 * @brief Writes up to @p count bytes from @p src to @p fd.
 *
 * @param[in,out] c An attached connection.
 * @param[in] fd The file descriptor to write to.
 * @param[in] src Source buffer.
 * @param[in] count Maximum number of bytes to write.
 * @param[out] put Receives the number of bytes actually written.
 * @return ZUZU_OK, or an error code.
 */
Err WriteFile(FsdConn *c, uint32_t fd, const void *src, uint32_t count, uint32_t *put);

/**
 * @brief Repositions the file offset of @p fd.
 *
 * @param[in,out] c An attached connection.
 * @param[in] fd The file descriptor.
 * @param[in] offset Offset relative to @p whence.
 * @param[in] whence An FsdWhence value.
 * @param[out] newpos Receives the new absolute position; may be NULL.
 * @return ZUZU_OK, or an error code.
 */
Err SeekFile(FsdConn *c, uint32_t fd, int64_t offset, uint32_t whence, int64_t *newpos);

/**
 * @brief Removes a file or empty directory.
 *
 * @param[in,out] c An attached connection.
 * @param[in] path Path to remove.
 * @return ZUZU_OK, ERR_BUSY if the file is open, or an error code.
 */
Err DeleteFile(FsdConn *c, const char *path);

/**
 * @brief Creates a directory.
 *
 * @param[in,out] c An attached connection.
 * @param[in] path Its path; the parent must exist.
 * @return ZUZU_OK, ERR_DUPLICATE if the path exists, or an error code.
 */
Err MakeDirectory(FsdConn *c, const char *path);

/**
 * @brief Tells how big and how full the disk is.
 *
 * @param[in,out] c An attached connection.
 * @param[out] out Receives the numbers.
 * @return ZUZU_OK, or an error code.
 */
Err GetDiskSpace(FsdConn *c, FsdSpace *out);

/**
 * @brief Writes everything about an open file to the disk.
 *
 * @param[in,out] c An attached connection.
 * @param[in] fd Its descriptor.
 * @return ZUZU_OK, or an error code.
 */
Err SyncFile(FsdConn *c, uint32_t fd);

/**
 * @brief Renames or moves a file or directory.
 *
 * @param[in,out] c An attached connection.
 * @param[in] from Its path.
 * @param[in] to Its new path; must not exist.
 * @return ZUZU_OK, or an error code.
 */
Err RenameFile(FsdConn *c, const char *from, const char *to);

/**
 * @brief Stats a file by path.
 *
 * @param[in,out] c An attached connection.
 * @param[in] path Path to stat.
 * @param[out] st Receives the file's stat info.
 * @return ZUZU_OK, or an error code.
 */
Err GetFileStat(FsdConn *c, const char *path, FsdStat *st);

/**
 * @brief Stats an open file by descriptor.
 *
 * @param[in,out] c An attached connection.
 * @param[in] fd The file descriptor.
 * @param[out] st Receives the file's stat info.
 * @return ZUZU_OK, or an error code.
 */
Err GetOpenFileStat(FsdConn *c, uint32_t fd, FsdStat *st);

/**
 * @brief Reads directory entries starting at @p start.
 *
 * @param[in,out] c An attached connection.
 * @param[in] path Directory path.
 * @param[in] start Index of the first entry to return.
 * @param[out] out Destination array of entries.
 * @param[in] max Capacity of @p out, in entries.
 * @param[out] count Receives the number of entries actually returned.
 * @return ZUZU_OK, or an error code.
 */
Err ReadDirectory(FsdConn *c, const char *path, uint32_t start, FsdDirEntry *out, uint32_t max,
                  uint32_t *count);

/**
 * @brief Reads a whole regular file into a fresh shm object, e.g. a program image for
 * SpawnProcessObj().
 *
 * @param[in,out] c An attached connection.
 * @param[in] path Path of the file to read.
 * @param[out] obj Receives the new object's handle on success; the caller closes it.
 * @param[out] len Receives the file size in bytes on success.
 * @return ZUZU_OK, or an error code.
 * @retval ERR_BADARG @p path is not a non-empty regular file.
 * @retval ERR_IO     The file ended before its stated size.
 */
Err ReadImageFile(FsdConn *c, const char *path, Handle *obj, size_t *len);

#ifdef __cplusplus
}
#endif

#endif /* ZUZU_FSD_CLIENT_H */
