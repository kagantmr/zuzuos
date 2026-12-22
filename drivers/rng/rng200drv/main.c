/**
 * @file
 * @brief BCM2711 hardware random number generator: feeds rndsvc.
 */

#include <dev/devm.h>
#include <dev/protocols/rnd.h>
#include <stdint.h>
#include <util/log.h>
#include <zuzu/service.h>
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

static const char *const rng_compat[] = {"brcm,bcm2711-rng200"};

static volatile uint8_t *g_regs;

static inline uint32_t RegRead(uint32_t off) { return *(volatile uint32_t *)(g_regs + off); }

static inline void RegWrite(uint32_t off, uint32_t v) { *(volatile uint32_t *)(g_regs + off) = v; }

/** @brief Map the generator and turn it on if the firmware has not. */
static Err RngInit(void)
{
    Handle dev = RequestDevice(WaitForService("/svc/devsvc"), rng_compat, 1, NULL);
    if (dev < 0) {
        LOG_ERROR(LOG_TAG, "RequestDevice failed: %s", StrToError(dev));
        return dev;
    }

    void *mmio = MemMap(dev, 0, PROT_RW);
    if (PtrIsErr(mmio)) {
        LOG_ERROR(LOG_TAG, "MemMap of registers failed: %s", StrToError((Err)(VirtAddr)mmio));
        return (Err)(VirtAddr)mmio;
    }
    g_regs = (volatile uint8_t *)mmio;

    if (RegRead(RNG_CTRL) & RNG_ENABLE_MASK)
        return ZUZU_OK;
    RegWrite(RNG_BIT_THRESHOLD, RNG_WARMUP_BITS);
    RegWrite(RNG_FIFO_COUNT, RNG_FIFO_THRESHOLD);
    RegWrite(RNG_CTRL, RNG_DIV_1MHZ | RNG_ENABLE_MASK);
    return ZUZU_OK;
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
 * @param[in] rnd   Port of RND_SERVICE.
 * @param[in] words How many, at most FIRST_WORDS.
 * @return ZUZU_OK, or an error from ReadWord() or RndAdd().
 */
static Err Push(Handle rnd, uint32_t words)
{
    uint32_t buf[FIRST_WORDS];
    for (uint32_t i = 0; i < words; i++) {
        Err rc = ReadWord(&buf[i]);
        if (rc != ZUZU_OK)
            return rc;
    }
    return RndAdd(rnd, (const uint8_t *)buf, RND_SRC_HW, words * CREDIT_PER_WORD,
                  words * sizeof(buf[0]));
}

int main(void)
{
    Err rc = RngInit();
    if (rc != ZUZU_OK)
        return rc;

    Handle rnd = WaitForService(RND_SERVICE);
    uint32_t words = FIRST_WORDS;
    for (;;) {
        rc = Push(rnd, words);
        if (rc != ZUZU_OK)
            LOG_WARN(LOG_TAG, "no entropy sent: %s", StrToError(rc));
        else
            words = REFRESH_WORDS;
        Sleep(REFRESH_MS);
    }
}
