/**
 * @file
 * @brief fsd protocol: files and directories.
 *
 * Every op needs a session (proto/session.h) with FSD_SHM_MIN to FSD_SHM_MAX bytes of shared
 * memory. Paths and file data go at the start of that memory; fsd copies a path out before using
 * it. File descriptors belong to the session and close with it.
 */

#ifndef PROTO_FS_H
#define PROTO_FS_H

#include <proto/msg.h>

/** @brief Service name of fsd. */
#define FSD_SERVICE "/svc/fsd"

/**
 * @brief Open a file: FsdRequest with a path and @c mode in, FsdOpenReply out.
 *
 * ERR_BUSY to write a file that is already open for writing, or to truncate one that is open.
 */
#define FSD_OPEN PROTO_OP(PROTO_FS, 1)
/** @brief Close @c fd: ProtoReply out. */
#define FSD_CLOSE PROTO_OP(PROTO_FS, 2)
/** @brief Read up to @c len bytes of @c fd to shared memory: FsdCountReply out. */
#define FSD_READ PROTO_OP(PROTO_FS, 3)
/** @brief Write @c len bytes of shared memory to @c fd: FsdCountReply out. */
#define FSD_WRITE PROTO_OP(PROTO_FS, 4)
/** @brief Move @c fd to @c offset, relative to @c whence: FsdSeekReply out. */
#define FSD_SEEK PROTO_OP(PROTO_FS, 5)
/** @brief Look up a path: FsdStatReply out. */
#define FSD_STAT PROTO_OP(PROTO_FS, 6)
/** @brief Look up @c fd: FsdStatReply out. */
#define FSD_FSTAT PROTO_OP(PROTO_FS, 7)
/** @brief Delete a file or empty directory: ProtoReply out; ERR_BUSY if the file is open. */
#define FSD_UNLINK PROTO_OP(PROTO_FS, 9)
/**
 * @brief Rename a path; both paths, each with its NUL, make up @c len: ProtoReply out.
 *
 * ERR_BUSY if the file is open.
 */
#define FSD_RENAME PROTO_OP(PROTO_FS, 10)
/**
 * @brief Read @c fd into another memory object: FsdCountReply out.
 *
 * Carries the object (PERM_MAP | PERM_WRITE); @c offset is where in it the data goes.
 */
#define FSD_READ_OBJ PROTO_OP(PROTO_FS, 11)
/** @brief Create a directory: ProtoReply out. */
#define FSD_MKDIR PROTO_OP(PROTO_FS, 12)
/** @brief Write everything about @c fd to the disk: ProtoReply out. */
#define FSD_SYNC PROTO_OP(PROTO_FS, 13)
/**
 * @brief List a directory from entry @c offset: FsdCountReply out, FsdDirEntry in memory.
 *
 * Op 8 was the same with 55-character names; it is retired so old programs get an error.
 */
#define FSD_READDIR PROTO_OP(PROTO_FS, 14)
/** @brief How big and how full the disk is: FsdSpaceReply out. */
#define FSD_SPACE PROTO_OP(PROTO_FS, 15)

/** @brief Least shared memory of a session, in bytes. */
#define FSD_SHM_MIN 4096u
/** @brief Shared memory for a client with no special needs, in bytes. */
#define FSD_SHM_DEFAULT (64u * 1024u)
/** @brief Most shared memory of a session, in bytes. */
#define FSD_SHM_MAX (4u * 1024u * 1024u)
/** @brief Longest file name, with its NUL. */
#define FSD_NAME_MAX 256u
/** @brief Longest path, with its NUL. */
#define FSD_PATH_MAX 256u

/** @brief FSD_OPEN: read access. */
#define FSD_MODE_READ 0x01
/** @brief FSD_OPEN: write access. */
#define FSD_MODE_WRITE 0x02
/** @brief FSD_OPEN: create the file; fail if it exists. */
#define FSD_MODE_CREATE_NEW 0x04
/** @brief FSD_OPEN: create the file, or truncate it if it exists (O_CREAT | O_TRUNC). */
#define FSD_MODE_CREATE_ALWAYS 0x08
/** @brief FSD_OPEN: create the file if it is missing (O_CREAT). */
#define FSD_MODE_OPEN_ALWAYS 0x10
/** @brief FSD_OPEN: open or create, positioned at the end (O_APPEND). */
#define FSD_MODE_OPEN_APPEND 0x30

/** @brief What an FSD_SEEK offset is relative to. */
typedef enum {
    FSD_SEEK_SET = 0, /**< The start of the file. */
    FSD_SEEK_CUR = 1, /**< The current position. */
    FSD_SEEK_END = 2  /**< The end of the file. */
} FsdWhence;

/** @brief Kind of a directory entry. */
typedef enum {
    FSD_TYPE_FILE = 0,   /**< Regular file. */
    FSD_TYPE_DIR = 1,    /**< Directory. */
    FSD_TYPE_SYMLINK = 2 /**< Symbolic link. */
} FsdFileType;

/** @brief Every request; fields an op does not use are 0. */
typedef struct {
    uint32_t op;     /**< The op. */
    uint32_t fd;     /**< File descriptor. */
    int64_t offset;  /**< FSD_SEEK, FSD_READDIR and FSD_READ_OBJ: see the op. */
    uint32_t len;    /**< Bytes to read or write, or length of the path with its NUL. */
    uint32_t whence; /**< FSD_SEEK: an FsdWhence. */
    uint32_t mode;   /**< FSD_OPEN: FSD_MODE_* flags. */
    uint32_t zero;   /**< 0. */
} FsdRequest;
PROTO_REQUEST(FsdRequest);
PROTO_ASSERT(sizeof(FsdRequest) == 32, "FsdRequest layout");

/** @brief An FSD_OPEN reply. */
typedef struct {
    Err status;  /**< ZUZU_OK, or an error code. */
    uint32_t fd; /**< The new file descriptor. */
} FsdOpenReply;
PROTO_REPLY(FsdOpenReply);

/** @brief A reply that counts bytes, or entries for FSD_READDIR. */
typedef struct {
    Err status;     /**< ZUZU_OK, or an error code. */
    uint32_t count; /**< Bytes or entries transferred. */
} FsdCountReply;
PROTO_REPLY(FsdCountReply);

/** @brief An FSD_SEEK reply. */
typedef struct {
    Err status;     /**< ZUZU_OK, or an error code. */
    uint32_t zero;  /**< 0. */
    int64_t offset; /**< The new position, from the start of the file. */
} FsdSeekReply;
PROTO_REPLY(FsdSeekReply);

/** @brief What fsd knows about a file. */
typedef struct {
    uint32_t size;   /**< File size in bytes. */
    uint8_t type;    /**< An FsdFileType. */
    uint8_t zero[3]; /**< 0. */
    uint32_t mtime;  /**< FAT date << 16 | FAT time; 0 when the file system cannot say. */
} FsdStat;

/** @brief An FSD_STAT or FSD_FSTAT reply. */
typedef struct {
    Err status;   /**< ZUZU_OK, or an error code. */
    FsdStat stat; /**< The file. */
} FsdStatReply;
PROTO_REPLY(FsdStatReply);

/** @brief Room on the disk. */
typedef struct {
    uint64_t total;      /**< Bytes files can take up in all. */
    uint64_t free;       /**< Bytes of that not in use. */
    uint32_t block_size; /**< Bytes a file's size is rounded up to on the disk. */
    uint32_t zero;       /**< 0. */
} FsdSpace;

/** @brief An FSD_SPACE reply. */
typedef struct {
    Err status;     /**< ZUZU_OK, or an error code. */
    uint32_t zero;  /**< 0. */
    FsdSpace space; /**< The disk. */
} FsdSpaceReply;
PROTO_REPLY(FsdSpaceReply);

/** @brief One directory entry. */
typedef struct {
    char name[FSD_NAME_MAX]; /**< NUL-terminated UTF-8 name. */
    uint32_t size;           /**< File size in bytes. */
    uint8_t type;            /**< An FsdFileType. */
    uint8_t zero[3];         /**< 0. */
} FsdDirEntry;
PROTO_ASSERT(sizeof(FsdDirEntry) == 264, "FsdDirEntry layout");

#endif /* PROTO_FS_H */
