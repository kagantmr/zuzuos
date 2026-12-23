/**
 * @file
 * @brief Random number service: blends entropy sources and serves random bytes on RND_SERVICE.
 */

#include <cpu/cycles.h>
#include <dev/protocols/rnd.h>
#include <monocypher.h>
#include <zuzu/service.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "rndsvc"
#include <util/log.h>

/** @brief Number of RND_GET calls that can wait for the first seed. */
#define MAX_PARKED 16
/** @brief Hardware credit that makes a reseed, in bits. */
#define SEED_BITS 256u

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
    Ticket ticket; /**< Call to answer with ReplyTo(). */
    uint32_t len;  /**< Bytes the caller asked for. */
} Parked;

static uint8_t g_pool[32];          /* everything mixed so far */
static uint8_t g_key[32];           /* current ChaCha20 key */
static uint32_t g_hw_bits;          /* hardware credit since last reseed */
static RndLevel g_level;            /* NONE, WEAK, STRONG */
static Parked g_parked[MAX_PARKED]; /* held RND_GETs */
static size_t g_parked_count;
static RndStatus g_stats;           /* counters; level and hw_bits are filled in on request */
static Handle g_port = -1;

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
        g_stats.source[source].last_ms = UptimeMs();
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
    g_stats.reseed_ms = UptimeMs();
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

/** @brief Reply with just a status word. */
static void ReplyStatus(Err status)
{
    memcpy(GetMessageBox(), &status, sizeof(status));
    Reply(sizeof(status), -1);
}

static uint32_t FillRandom(uint32_t len)
{
    RndGetReply *rep = (RndGetReply *)GetMessageBox();
    rep->status = ZUZU_OK;
    rep->len = len;
    Generate(rep->data, len);
    g_stats.gets++;
    g_stats.bytes_out += len;
    return (uint32_t)offsetof(RndGetReply, data) + len;
}

static void HandleGet(uint32_t xlen)
{
    RndGetRequest req;
    if (xlen < sizeof(req)) {
        ReplyStatus(ERR_BADARG);
        return;
    }
    memcpy(&req, GetMessageBox(), sizeof(req));
    if (req.len > RND_DATA_MAX) {
        ReplyStatus(ERR_OVERFLOW);
        return;
    }

    if (g_level == RND_LEVEL_NONE) {
        if (g_parked_count == MAX_PARKED) {
            ReplyStatus(ERR_BUSY);
            return;
        }
        Ticket t = 0;
        Err rc = Hold(&t);
        if (rc != ZUZU_OK) {
            ReplyStatus(rc);
            return;
        }
        g_parked[g_parked_count++] = (Parked){.ticket = t, .len = req.len};
        return;
    }

    Reply(FillRandom(req.len), -1);
}

/** @brief Give every parked call its own random bytes. */
static void AnswerParked(void)
{
    for (uint32_t i = 0; i < g_parked_count; i++)
        ReplyTo(g_parked[i].ticket, FillRandom(g_parked[i].len), -1);
    g_parked_count = 0;
}

/**
 * @brief Mix a client's entropy, and reseed once hardware has given enough of it.
 * @param[in] xlen Request length in bytes.
 */
static void HandleAdd(uint32_t xlen)
{
    RndAddRequest req;
    uint32_t hdr = (uint32_t)offsetof(RndAddRequest, data);
    if (xlen < hdr || xlen > sizeof(req)) {
        ReplyStatus(ERR_BADARG);
        return;
    }
    memcpy(&req, GetMessageBox(), xlen);
    if (req.len > RND_DATA_MAX) {
        ReplyStatus(ERR_OVERFLOW);
        return;
    }
    if (xlen < hdr + req.len || req.credit > req.len * 8u) {
        ReplyStatus(ERR_BADARG);
        return;
    }

    Mix(req.source, req.data, req.len);
    crypto_wipe(&req.data, sizeof(req.data));
    ReplyStatus(ZUZU_OK);

    if (req.source != RND_SRC_HW)
        return;
    g_hw_bits += req.credit;
    if (g_hw_bits < SEED_BITS)
        return;

    Reseed();
    g_hw_bits = 0;
    if (g_level != RND_LEVEL_STRONG) {
        g_level = RND_LEVEL_STRONG;
        LOG_INFO(LOG_TAG, "seeded from hardware");
    }
    AnswerParked();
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

/** @brief Seed from software sources, when no hardware source came in time. */
static void SeedWeak(void)
{
    uint64_t now = UptimeUs();
    Mix(RND_SRC_BOOT, (const uint8_t *)&now, sizeof(now));
    uint32_t changed = Jitter();
    Reseed();
    g_level = RND_LEVEL_WEAK;
    LOG_WARN(LOG_TAG, "no hardware source, seeded from timing jitter (%u of %u timings changed)",
             (unsigned)changed, JITTER_BATCH * JITTER_BATCHES);
    AnswerParked();
}

/** @brief Reply with the seed level and counters. */
static void HandleStatus(void)
{
    RndStatus st = g_stats;
    st.status = ZUZU_OK;
    st.level = g_level;
    st.hw_bits = g_hw_bits;
    memcpy(GetMessageBox(), &st, sizeof(st));
    Reply(sizeof(st), -1);
}

static void HandleRequest(const PortWaitResult *r)
{
    if (r->granted >= 0)
        HandleClose(r->granted);

    uint32_t cmd = 0;
    if (r->xlen >= sizeof(cmd))
        memcpy(&cmd, GetMessageBox(), sizeof(cmd));

    switch (cmd) {
    case RND_ADD:
        HandleAdd(r->xlen);
        break;
    case RND_GET:
        HandleGet(r->xlen);
        break;
    case RND_STATUS:
        HandleStatus();
        break;
    default:
        ReplyStatus(ERR_NOSYS);
        break;
    }
}

int main(void)
{

    g_port = CreatePort();

    if (g_port < 0) {
        LOG_ERROR(LOG_TAG, "Couldn't create port");
        return g_port;
    }

    Err rc = RegisterService(RND_SERVICE, g_port);
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "Couldn't register with name server: %s", StrToError(rc));
        return rc;
    }

    uint64_t deadline = UptimeMs() + 1000;

    for (;;) {
        Duration timeout = TIMEOUT_INFINITE;
        if (g_level == RND_LEVEL_NONE) {
            uint64_t now = UptimeMs();
            timeout = now < deadline ? (Duration)(deadline - now) : TIMEOUT_POLL;
        }

        PortWaitResult r = WaitOnPort(g_port, timeout);
        if (r.status == ZUZU_OK)
            HandleRequest(&r);

        if (g_level == RND_LEVEL_NONE && UptimeMs() >= deadline)
            SeedWeak();
    }

    return ZUZU_OK;
}
