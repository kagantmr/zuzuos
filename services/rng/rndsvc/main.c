/**
 * @file
 * @brief Random number service: blends entropy sources and serves random bytes on RND_SERVICE.
 */

#include <cpu/cycles.h>
#include <monocypher.h>
#include <msg/server.h>
#include <proto/rnd.h>
#include <stddef.h>
#include <string.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "rndsvc"
#include <util/log.h>

/** @brief Number of RND_GET calls that can wait for the first seed. */
#define MAX_PARKED 16
/** @brief Hardware credit that makes a reseed, in bits. */
#define SEED_BITS 256u
/** @brief How long a hardware source has to seed first, in milliseconds. */
#define WEAK_SEED_MS 1000u

/** @brief Timings mixed at once. */
#define JITTER_BATCH 64u
/** @brief Batches in one Jitter() run. */
#define JITTER_BATCHES 16u
/** @brief Memory accesses in one timing. */
#define JITTER_STEPS 64u
/** @brief Bytes of memory a timing walks through. */
#define JITTER_WORK 16384u

/** @brief An RND_GET call held until the first seed. */
typedef struct {
    Deferred call; /**< The call. */
    uint32_t len;  /**< Bytes the caller asked for. */
} Parked;

static uint8_t g_pool[32];          /* everything mixed so far */
static uint8_t g_key[32];           /* current ChaCha20 key */
static uint32_t g_hw_bits;          /* hardware credit since last reseed */
static RndLevel g_level;            /* NONE, WEAK, STRONG */
static Parked g_parked[MAX_PARKED]; /* held RND_GETs */
static size_t g_parked_count;
static RndStatusReply g_stats; /* counters; level and hw_bits are filled in on request */
static Loop g_loop;
static LoopTimer g_weak_timer;

static void Mix(uint32_t source, const uint8_t *data, uint32_t len)
{
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, 32);
    crypto_blake2b_update(&ctx, g_pool, 32);
    crypto_blake2b_update(&ctx, (const uint8_t *)&source, sizeof(source));
    crypto_blake2b_update(&ctx, (const uint8_t *)&len, sizeof(len));
    crypto_blake2b_update(&ctx, data, len);
    crypto_blake2b_final(&ctx, g_pool);

    if (source < RND_SRC_COUNT) {
        g_stats.source[source].last_ms = GetUptimeMs();
        g_stats.source[source].adds++;
        g_stats.source[source].bytes += len;
    }
}

static void Reseed(void)
{
    crypto_blake2b_ctx ctx;

    crypto_blake2b_init(&ctx, 32);
    crypto_blake2b_update(&ctx, (const uint8_t *)"K", 1);
    crypto_blake2b_update(&ctx, g_key, 32);
    crypto_blake2b_update(&ctx, g_pool, 32);
    crypto_blake2b_final(&ctx, g_key);

    crypto_blake2b_init(&ctx, 32);
    crypto_blake2b_update(&ctx, (const uint8_t *)"P", 1);
    crypto_blake2b_update(&ctx, g_pool, 32);
    crypto_blake2b_final(&ctx, g_pool);

    g_stats.reseeds++;
    g_stats.reseed_ms = GetUptimeMs();
}

/**
 * @brief Write random bytes and replace the key.
 * @param[out] out Receives @p len bytes.
 * @param[in]  len Bytes wanted, at most RND_DATA_MAX.
 */
static void Generate(uint8_t *out, uint32_t len)
{
    static const uint8_t nonce[8];
    uint8_t block[sizeof(g_key) + RND_DATA_MAX];

    crypto_chacha20_djb(block, NULL, sizeof(g_key) + len, g_key, nonce, 0);
    memcpy(g_key, block, sizeof(g_key));
    memcpy(out, block + sizeof(g_key), len);
    crypto_wipe(block, sizeof(block));
}

/**
 * @brief Fill in an RND_GET reply.
 * @param[out] rep Receives @p len random bytes.
 * @param[in]  len Bytes wanted, at most RND_DATA_MAX.
 * @return Length of the reply in bytes.
 */
static uint32_t FillRandom(RndGetReply *rep, uint32_t len)
{
    rep->status = ZUZU_OK;
    rep->len = len;
    Generate(rep->data, len);
    g_stats.gets++;
    g_stats.bytes_out += len;
    return (uint32_t)offsetof(RndGetReply, data) + len;
}

static Err OnGet(Request *r, const void *msg)
{
    const RndGetRequest *req = msg;
    if (req->len > RND_DATA_MAX)
        return ERR_OVERFLOW;

    if (g_level == RND_LEVEL_NONE) {
        if (g_parked_count == MAX_PARKED)
            return ERR_BUSY;
        Parked *p = &g_parked[g_parked_count];
        TRY(DeferRequest(r, &p->call));
        p->len = req->len;
        g_parked_count++;
        return ZUZU_OK;
    }

    RndGetReply rep;
    Err rc = ReplyMessage(r, &rep, FillRandom(&rep, req->len));
    crypto_wipe(&rep, sizeof(rep));
    return rc;
}

/** @brief Give every parked call its own random bytes. */
static void AnswerParked(void)
{
    RndGetReply rep;
    for (uint32_t i = 0; i < g_parked_count; i++)
        ReplyDeferred(&g_parked[i].call, &rep, FillRandom(&rep, g_parked[i].len));
    crypto_wipe(&rep, sizeof(rep));
    g_parked_count = 0;
}

/** @brief Mix a client's entropy, and reseed once hardware has given enough of it. */
static Err OnAdd(Request *r, const void *msg)
{
    const RndAddRequest *req = msg;
    if (req->len > RND_DATA_MAX)
        return ERR_OVERFLOW;
    if (r->len < offsetof(RndAddRequest, data) + req->len || req->credit > req->len * 8u)
        return ERR_BADARG;

    Mix(req->source, req->data, req->len);
    if (req->source != RND_SRC_HW)
        return ZUZU_OK;
    g_hw_bits += req->credit;
    if (g_hw_bits < SEED_BITS)
        return ZUZU_OK;

    Reseed();
    g_hw_bits = 0;
    if (g_level != RND_LEVEL_STRONG) {
        g_level = RND_LEVEL_STRONG;
        CancelLoopTimer(&g_loop, &g_weak_timer);
        LOG_INFO(LOG_TAG, "seeded from hardware");
    }
    AnswerParked();
    return ZUZU_OK;
}

/**
 * @brief Time small walks through memory and mix the timings into the pool.
 * @return How many timings differed from the one before.
 */
static uint32_t Jitter(void)
{
    static volatile uint8_t work[JITTER_WORK];
    uint32_t times[JITTER_BATCH];
    uint32_t pos = 0, last = 0, changed = 0;

    for (uint32_t n = 0; n < JITTER_BATCHES; n++) {
        for (uint32_t i = 0; i < JITTER_BATCH; i++) {
            uint32_t start = ArchMeasure();
            for (uint32_t k = 0; k < JITTER_STEPS; k++) {
                work[pos]++;
                pos = (pos * 5u + work[pos] + last + 1u) % JITTER_WORK;
            }
            times[i] = ArchMeasure() - start;
            if (times[i] != last)
                changed++;
            last = times[i];
        }
        Mix(RND_SRC_JITTER, (const uint8_t *)times, sizeof(times));
    }
    crypto_wipe(times, sizeof(times));
    return changed;
}

/**
 * @brief Seed from software sources, when no hardware source came in time.
 * @param[in] ctx Unused.
 */
static void SeedWeak(void *ctx)
{
    (void)ctx;
    uint64_t now = GetUptimeUs();
    Mix(RND_SRC_BOOT, (const uint8_t *)&now, sizeof(now));
    uint32_t changed = Jitter();
    Reseed();
    g_level = RND_LEVEL_WEAK;
    LOG_WARN(LOG_TAG, "no hardware source, seeded from timing jitter (%u of %u timings changed)",
             (unsigned)changed, JITTER_BATCH * JITTER_BATCHES);
    AnswerParked();
}

/** @brief Reply with the seed level and counters. */
static Err OnStatus(Request *r, const void *msg)
{
    (void)msg;
    RndStatusReply rep = g_stats;
    rep.level = g_level;
    rep.hw_bits = g_hw_bits;
    return ReplyMessage(r, &rep, sizeof(rep));
}

static const Op kOps[] = {
    {RND_ADD, offsetof(RndAddRequest, data), 0, OnAdd},
    {RND_GET, sizeof(RndGetRequest), 0, OnGet},
    {RND_STATUS, sizeof(ProtoRequest), 0, OnStatus},
};

int main(void)
{
    static Server server;
    TRY(InitLoop(&g_loop));
    Err rc =
        StartServer(&server, &g_loop,
                    &(ServerSpec){.name = RND_SERVICE, .ops = kOps, .op_count = OP_COUNT(kOps)});
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "cannot start: %s", StrToError(rc));
        return rc;
    }
    SetLoopTimer(&g_loop, &g_weak_timer, WEAK_SEED_MS, SeedWeak, NULL);
    return RunLoop(&g_loop);
}
