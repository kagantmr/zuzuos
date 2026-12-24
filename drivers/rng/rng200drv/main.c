/**
 * @file
 * @brief BCM2711 hardware random number generator: feeds rndsvc.
 */

#include <driver/device.h>
#include <loop/loop.h>
#include <msg/client.h>
#include <rnd/rnd.h>
#include <stdint.h>
#include <util/log.h>
#include <zuzu/zuzu.h>

#define LOG_TAG "rng200drv"

#define RNG_CTRL 0x00u
#define RNG_BIT_COUNT 0x0Cu
#define RNG_BIT_THRESHOLD 0x10u
#define RNG_FIFO_DATA 0x20u
#define RNG_FIFO_COUNT 0x24u

#define RNG_ENABLE_MASK 0x1FFFu
#define RNG_DIV_1MHZ (3u << 13)
#define RNG_FIFO_COUNT_MASK 0xFFu
#define RNG_FIFO_THRESHOLD (2u << 8)
/** @brief Bits the generator discards after it is turned on. */
#define RNG_WARMUP_BITS 0x40000u
/** @brief RNG_BIT_COUNT must pass this before the FIFO is read. */
#define RNG_MIN_BITS 16u

/** @brief Longest wait for one word, in milliseconds. */
#define READ_TRIES 1000u
/** @brief Words in the first push: enough credit to seed rndsvc. */
#define FIRST_WORDS 16u
/** @brief Words in each later push. */
#define REFRESH_WORDS 8u
/** @brief Milliseconds between pushes. */
#define REFRESH_MS 60000u
/** @brief Entropy claimed per word, in bits: half of it. */
#define CREDIT_PER_WORD 16u

static const char *const kCompat[] = {"brcm,bcm2711-rng200"};

static Device g_dev;
static Loop g_loop;
static LoopTimer g_refresh;
static Handle g_rnd;

static inline volatile uint32_t *Reg(uint32_t off)
{
    return (volatile uint32_t *)((volatile uint8_t *)g_dev.regs + off);
}

static inline uint32_t RegRead(uint32_t off) { return *Reg(off); }

static inline void RegWrite(uint32_t off, uint32_t v) { *Reg(off) = v; }

/** @brief Turn the generator on if the firmware has not. */
static void RngEnable(void)
{
    if (RegRead(RNG_CTRL) & RNG_ENABLE_MASK)
        return;
    RegWrite(RNG_BIT_THRESHOLD, RNG_WARMUP_BITS);
    RegWrite(RNG_FIFO_COUNT, RNG_FIFO_THRESHOLD);
    RegWrite(RNG_CTRL, RNG_DIV_1MHZ | RNG_ENABLE_MASK);
}

/**
 * @brief Read one random word.
 * @param[out] out Receives the word.
 * @return ZUZU_OK, ERR_TIMEOUT if none came, or ERR_IO if the generator repeats itself.
 */
static Err ReadWord(uint32_t *out)
{
    static uint32_t last;
    static bool have_last;

    for (uint32_t i = 0; i < READ_TRIES; i++) {
        if (RegRead(RNG_BIT_COUNT) > RNG_MIN_BITS &&
            (RegRead(RNG_FIFO_COUNT) & RNG_FIFO_COUNT_MASK)) {
            uint32_t w = RegRead(RNG_FIFO_DATA);
            bool stuck = have_last && w == last;
            last = w;
            have_last = true;
            if (stuck)
                return ERR_IO;
            *out = w;
            return ZUZU_OK;
        }
        Sleep(1);
    }
    return ERR_TIMEOUT;
}

/**
 * @brief Read random words and add them to rndsvc's pool.
 * @param[in] words How many, at most FIRST_WORDS.
 * @return ZUZU_OK, or an error from ReadWord() or AddEntropy().
 */
static Err Push(uint32_t words)
{
    uint32_t buf[FIRST_WORDS];
    for (uint32_t i = 0; i < words; i++) {
        Err rc = ReadWord(&buf[i]);
        if (rc != ZUZU_OK)
            return rc;
    }
    return AddEntropy(g_rnd, RND_SRC_HW, words * CREDIT_PER_WORD, buf, words * sizeof(buf[0]));
}

/**
 * @brief Loop timer: send more entropy, and come back for the next time.
 * @param[in] ctx Unused.
 */
static void Refresh(void *ctx)
{
    (void)ctx;
    static uint32_t words = FIRST_WORDS;
    Err rc = Push(words);
    if (rc != ZUZU_OK)
        LOG_WARN(LOG_TAG, "no entropy sent: %s", StrToError(rc));
    else
        words = REFRESH_WORDS;
    SetLoopTimer(&g_loop, &g_refresh, REFRESH_MS, Refresh, NULL);
}

int main(void)
{
    Err rc = OpenDevice(&g_dev, kCompat, 1);
    if (rc != ZUZU_OK) {
        LOG_ERROR(LOG_TAG, "cannot open the generator: %s", StrToError(rc));
        return rc;
    }
    RngEnable();
    TRY(FindService(RND_SERVICE, TIMEOUT_INFINITE, &g_rnd));
    TRY(InitLoop(&g_loop));
    Refresh(NULL);
    return RunLoop(&g_loop);
}
