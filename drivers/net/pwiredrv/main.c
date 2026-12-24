/**
 * @file main.c
 *
 * @brief pwiredrv: a pseudo wire between two netd instances.
 *
 * Usage: pwiredrv <service-a> <service-b>. The driver attaches to both and copies every frame one
 * side transmits into the other side's rx ring.
 */

#include <net/nic.h>
#include <stdio.h>
#include <string.h>
#include <util/log.h>

#define LOG_TAG "pwiredrv"

/** @brief The two ends of the wire. */
static NicDrv g_end[2];

/** @brief Moves every frame @p from transmitted into @p to's rx ring. */
static void Carry(NicDrv *from, NicDrv *to)
{
    if (!from->shm || !to->shm)
        return;
    const NicFrame *f;
    while ((f = PeekPacket(&from->shm->tx)) != NULL) {
        from->shm->stats.stat[NIC_STAT_TX_PACKETS]++;
        PushNicFrame(to, f->data, f->len);
        ConsumePacket(&from->shm->tx);
    }
    FlushNicFrames(to);
}

/** @brief One of the netds has frames to send. */
static void OnNetd(void *ctx)
{
    (void)ctx;
    Carry(&g_end[0], &g_end[1]);
    Carry(&g_end[1], &g_end[0]);
}

/** @brief FNV-1a over both service names, so each wire gets its own MAC pair. */
static uint32_t WireHash(const char *a, const char *b)
{
    uint32_t h = 2166136261u;
    for (const char *p = a; *p; p++)
        h = (h ^ (uint8_t)*p) * 16777619u;
    h = (h ^ '|') * 16777619u;
    for (const char *p = b; *p; p++)
        h = (h ^ (uint8_t)*p) * 16777619u;
    return h;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        printf("usage: pwiredrv <netd-service-a> <netd-service-b>\n");
        return ERR_BADARG;
    }

    static Loop loop;
    TRY(InitLoop(&loop));
    uint32_t h = WireHash(argv[1], argv[2]);
    for (int i = 0; i < 2; i++) {
        NicDrvSpec spec = {
            .service = argv[1 + i],
            .type = NIC_TYPE_PWIRE,
            .mac = {0x02, 0x70, 0x77, (uint8_t)(h >> 8), (uint8_t)h, (uint8_t)(i + 1)},
            .loop = &loop,
            .on_bell = OnNetd,
        };
        Err rc = OpenNicDriver(&g_end[i], &spec);
        if (rc != ZUZU_OK) {
            LOG_ERROR(LOG_TAG, "cannot attach to %s: %s", argv[1 + i], StrToError(rc));
            return rc;
        }
        LOG_INFO(LOG_TAG, "%s is %s on end %c", argv[1 + i], g_end[i].name, 'a' + i);
    }
    OnNetd(NULL);
    return RunLoop(&loop);
}
