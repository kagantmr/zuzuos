#include "ff.h"
#include "diskio.h"

#include <block/client.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time/time.h>
#include <zuzu/uptime.h>

#define FAT32D_DRIVE 0
#define FAT32D_SECTOR_SIZE 512u
#define FAT32D_SECTOR_COUNT 131072u

/* The block driver and fsd start in the same boot batch, so the first mount can come before the
 * driver has registered. */
#define DISK_WAIT_MS 2000

static bool g_open;
static BlockDev g_disk;

static bool DiskOpen(void)
{
    if (!g_open)
        g_open = OpenBlockDevice(&g_disk, BLOCK_SD_CARD, DISK_WAIT_MS) == ZUZU_OK;
    return g_open;
}

DSTATUS disk_status(BYTE pdrv)
{
    if (pdrv != FAT32D_DRIVE) {
        return STA_NOINIT;
    }
    return g_open ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    if (pdrv != FAT32D_DRIVE) {
        return STA_NOINIT;
    }
    return DiskOpen() ? 0 : STA_NOINIT;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != FAT32D_DRIVE || buff == NULL || count == 0) {
        return RES_PARERR;
    }
    if (!DiskOpen()) {
        return RES_NOTRDY;
    }

    uint32_t per = (uint32_t)g_disk.buf.size / FAT32D_SECTOR_SIZE;
    for (UINT done = 0; done < count;) {
        uint32_t n = count - done < per ? count - done : per;
        if (ReadBlocks(&g_disk, (uint32_t)(sector + done), n) != ZUZU_OK) {
            return RES_ERROR;
        }
        memcpy(buff + (done * FAT32D_SECTOR_SIZE), g_disk.buf.ptr, n * FAT32D_SECTOR_SIZE);
        done += n;
    }

    return RES_OK;
}

#if FF_FS_READONLY == 0
DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != FAT32D_DRIVE || buff == NULL || count == 0) {
        return RES_PARERR;
    }
    if (!DiskOpen()) {
        return RES_NOTRDY;
    }

    uint32_t per = (uint32_t)g_disk.buf.size / FAT32D_SECTOR_SIZE;
    for (UINT done = 0; done < count;) {
        uint32_t n = count - done < per ? count - done : per;
        memcpy(g_disk.buf.ptr, buff + (done * FAT32D_SECTOR_SIZE), n * FAT32D_SECTOR_SIZE);
        if (WriteBlocks(&g_disk, (uint32_t)(sector + done), n) != ZUZU_OK) {
            return RES_ERROR;
        }
        done += n;
    }

    return RES_OK;
}
#endif

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    if (pdrv != FAT32D_DRIVE) {
        return RES_PARERR;
    }
    if (!DiskOpen()) {
        return RES_NOTRDY;
    }

    switch (cmd) {
    case CTRL_SYNC:
        return RES_OK;

    case GET_SECTOR_COUNT:
        if (buff == NULL) {
            return RES_PARERR;
        }
        *(LBA_t *)buff = (LBA_t)(g_disk.block_count ? g_disk.block_count : FAT32D_SECTOR_COUNT);
        return RES_OK;

    default:
        return RES_PARERR;
    }
}

/** @brief Unix time of 2025-01-01 00:00:00 UTC, in seconds. */
#define FATTIME_BASE_SECS 1735689600LL

/* UTC. Until timesvc's first sync, timestamps count up from 2025-01-01 00:00:00 at
 * boot. They have to change when a file is rewritten: zzsh's image cache
 * decides staleness by (size, mtime). FAT resolution is 2 seconds. */
static bool IsLeap(uint32_t y) { return (y % 4u == 0 && y % 100u != 0) || y % 400u == 0; }

DWORD get_fattime(void)
{
    static const uint8_t month_days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    uint64_t s = GetUptimeMs() / 1000u;
    int64_t unix_us;
    if (ReadTime(&unix_us) && unix_us / 1000000 >= FATTIME_BASE_SECS)
        s = (uint64_t)(unix_us / 1000000 - FATTIME_BASE_SECS);
    uint32_t days = (uint32_t)(s / 86400u);
    uint32_t secs = (uint32_t)(s % 86400u);

    uint32_t year = 2025;
    while (days >= (IsLeap(year) ? 366u : 365u)) {
        days -= IsLeap(year) ? 366u : 365u;
        year++;
    }
    uint32_t mon = 0;
    while (days >= month_days[mon] + (mon == 1 && IsLeap(year) ? 1u : 0u)) {
        days -= month_days[mon] + (mon == 1 && IsLeap(year) ? 1u : 0u);
        mon++;
    }

    return ((DWORD)(year - 1980) << 25) | ((DWORD)(mon + 1) << 21) | ((DWORD)(days + 1) << 16) |
           ((DWORD)(secs / 3600u) << 11) | ((DWORD)((secs / 60u) % 60u) << 5) |
           (DWORD)((secs % 60u) / 2u);
}
