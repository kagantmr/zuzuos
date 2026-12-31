#include "../fatfs/ff.h"
#include "backend.h"
#include <stdbool.h>
#include <string.h>

static Err fres_to_err(FRESULT fr)
{
    switch (fr) {
    case FR_OK:
        return ZUZU_OK;
    case FR_NO_FILE:
    case FR_NO_PATH:
        return ERR_NOENT;
    case FR_EXIST:
        return ERR_DUPLICATE;
    case FR_DENIED:
    case FR_WRITE_PROTECTED:
        return ERR_NOPERM;
    case FR_INVALID_NAME:
    case FR_INVALID_PARAMETER:
    case FR_INVALID_OBJECT:
        return ERR_MALFORMED;
    case FR_TOO_MANY_OPEN_FILES:
        return ERR_BUFFULL;
    case FR_NOT_ENOUGH_CORE:
        return ERR_NOMEM;
    case FR_DISK_ERR:
    case FR_INT_ERR:
    case FR_NOT_READY:
    default:
        return ERR_IO;
    }
}

static FATFS fs;

/** @brief An open file; the list lets fsd refuse what would damage it. */
typedef struct FatFile {
    FIL fil;              /**< FatFs's state. */
    struct FatFile *next; /**< Next open file. */
} FatFile;

static FatFile *g_open;

/**
 * @brief Whether a file is open.
 *
 * @param[in] path    Its path.
 * @param[in] writers Whether to look only at files open for writing.
 * @return true if it is; false also if there is no such file.
 */
static bool IsOpen(const char *path, bool writers)
{
    static FIL probe;
    if (!g_open || f_open(&probe, path, FA_READ) != FR_OK)
        return false;
    bool open = false;
    for (const FatFile *f = g_open; f && !open; f = f->next)
        open = f->fil.dir_sect == probe.dir_sect && f->fil.dir_ptr == probe.dir_ptr &&
               (!writers || (f->fil.flag & FA_WRITE));
    f_close(&probe);
    return open;
}

static Err fat_open(void *ctx, void *file, const char *path, uint32_t mode)
{
    (void)ctx;
    if ((mode & FSD_MODE_CREATE_ALWAYS) && IsOpen(path, false))
        return ERR_BUSY;
    if ((mode & FSD_MODE_WRITE) && IsOpen(path, true))
        return ERR_BUSY;
    FatFile *f = file;
    TRY(fres_to_err(f_open(&f->fil, path, (BYTE)mode)));
    f->next = g_open;
    g_open = f;
    return ZUZU_OK;
}

static Err fat_close(void *ctx, void *file)
{
    (void)ctx;
    FatFile *f = file;
    for (FatFile **p = &g_open; *p; p = &(*p)->next) {
        if (*p == f) {
            *p = f->next;
            break;
        }
    }
    return fres_to_err(f_close(&f->fil));
}

static Err fat_read(void *ctx, void *file, void *buf, uint32_t count, uint32_t *got)
{
    (void)ctx;
    UINT br = 0;
    FRESULT rc = f_read(&((FatFile *)file)->fil, buf, count, &br);
    *got = br;
    if (rc != FR_OK && *got == 0)
        return fres_to_err(rc);
    return ZUZU_OK;
}

static Err fat_write(void *ctx, void *file, const void *buf, uint32_t count, uint32_t *put)
{

    (void)ctx;
    UINT bw = 0;
    FRESULT rc = f_write(&((FatFile *)file)->fil, buf, count, &bw);
    *put = bw;
    if (rc != FR_OK && *put == 0)
        return fres_to_err(rc);
    return ZUZU_OK;
}

static Err fat_seek(void *ctx, void *file, int64_t off, uint32_t whence, int64_t *newpos)
{
    (void)ctx;
    switch (whence) {
    case FSD_SEEK_SET:
        break;
    case FSD_SEEK_CUR:
        off += f_tell(&((FatFile *)file)->fil);
        break;
    case FSD_SEEK_END:
        off += f_size(&((FatFile *)file)->fil);
        break;
    default:
        return ERR_MALFORMED;
    }
    if (off < 0 || off > 0xFFFFFFFFLL)
        return ERR_MALFORMED;

    FRESULT rc = f_lseek(&((FatFile *)file)->fil, (FSIZE_t)off);
    if (rc != FR_OK)
        return fres_to_err(rc);
    *newpos = (int64_t)f_tell(&((FatFile *)file)->fil);
    return ZUZU_OK;
}

static Err fat_stat(void *ctx, const char *path, FsdStat *out)
{
    (void)ctx;
    const char *p = path;
    while (*p == '/')
        p++;
    if (*p == '\0') {
        out->size = 0;
        out->type = FSD_TYPE_DIR;
        out->mtime = 0;
        return ZUZU_OK;
    }
    FILINFO fno;
    FRESULT rc = f_stat(path, &fno);
    if (rc != FR_OK)
        return fres_to_err(rc);
    out->size = (uint32_t)fno.fsize;
    out->type = (fno.fattrib & AM_DIR) ? FSD_TYPE_DIR : FSD_TYPE_FILE;
    out->mtime = ((uint32_t)fno.fdate << 16) | fno.ftime;
    return ZUZU_OK;
}

static Err fat_readdir(void *ctx, const char *path, uint32_t start, FsdDirEntry *out, uint32_t max,
                       uint32_t *count)
{
    (void)ctx;
    *count = 0;

    DIR dir;
    FRESULT rc = f_opendir(&dir, path);
    if (rc != FR_OK)
        return fres_to_err(rc);

    FILINFO fno;

    /* phase 1: skip `start` entries */
    for (uint32_t i = 0; i < start; i++) {
        rc = f_readdir(&dir, &fno);
        if (rc != FR_OK) {
            f_closedir(&dir);
            return fres_to_err(rc);
        }
        if (fno.fname[0] == '\0') {
            f_closedir(&dir);
            return ZUZU_OK;
        } /* past the end */
    }

    /* phase 2: fill up to `max` */
    while (*count < max) {
        rc = f_readdir(&dir, &fno);
        if (rc != FR_OK) {
            f_closedir(&dir);
            return fres_to_err(rc);
        }
        if (fno.fname[0] == '\0')
            break; /* end of directory */

        FsdDirEntry *e = &out[*count];
        memset(e, 0, sizeof(*e));
        strncpy(e->name, fno.fname, sizeof(e->name) - 1);
        e->size = (uint32_t)fno.fsize;
        e->type = (fno.fattrib & AM_DIR) ? FSD_TYPE_DIR : FSD_TYPE_FILE;
        (*count)++;
    }

    f_closedir(&dir);
    return ZUZU_OK;
}

static Err fat_unlink(void *ctx, const char *path)
{
    (void)ctx;
    if (IsOpen(path, false))
        return ERR_BUSY;
    FRESULT rc = f_unlink(path);
    return fres_to_err(rc);
}

static Err fat_rename(void *ctx, const char *from, const char *to)
{
    (void)ctx;
    if (IsOpen(from, false))
        return ERR_BUSY;
    FRESULT rc = f_rename(from, to);
    return fres_to_err(rc);
}

static Err fat_mkdir(void *ctx, const char *path)
{
    (void)ctx;
    return fres_to_err(f_mkdir(path));
}

static Err fat_sync(void *ctx, void *file)
{
    (void)ctx;
    return fres_to_err(f_sync(&((FatFile *)file)->fil));
}

static Err fat_space(void *ctx, FsdSpace *out)
{
    (void)ctx;
    DWORD free = 0;
    FATFS *vol = NULL;
    FRESULT rc = f_getfree("", &free, &vol);
    if (rc != FR_OK)
        return fres_to_err(rc);
    out->block_size = (uint32_t)vol->csize * FF_MIN_SS;
    out->total = (uint64_t)(vol->n_fatent - 2) * out->block_size;
    out->free = (uint64_t)free * out->block_size;
    return ZUZU_OK;
}

static Err fat_mount(void **ctx_out)
{
    FRESULT rc = f_mount(&fs, "", 1);
    *ctx_out = &fs;
    return fres_to_err(rc);
}
static Err fat_unmount(void *ctx)
{
    (void)ctx;
    return fres_to_err(f_unmount(""));
}

const fs_backend_t fat_backend = {
    .name = "fatfs",
    .open = fat_open,
    .close = fat_close,
    .read = fat_read,
    .write = fat_write,
    .seek = fat_seek,
    .stat = fat_stat,
    .readdir = fat_readdir,
    .unlink = fat_unlink,
    .rename = fat_rename,
    .mkdir = fat_mkdir,
    .sync = fat_sync,
    .space = fat_space,
    .mount = fat_mount,
    .unmount = fat_unmount,
    .file_size = sizeof(FatFile),
};

_Static_assert(sizeof(FatFile) <= MAX_BACKEND_FILE_SIZE, "FatFile exceeds MAX_BACKEND_FILE_SIZE");
