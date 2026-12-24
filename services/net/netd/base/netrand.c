#include "base/netrand.h"
#include <monocypher.h>
#include <msg/client.h>
#include <rnd/rnd.h>
#include <string.h>
#include <zuzu/handle.h>

static uint8_t g_key[32];    /* current ChaCha20 key */
static uint32_t g_words[64]; /* random words ready to hand out */
static uint32_t g_left;      /* how many are left */

static void Refill(void)
{
    static const uint8_t nonce[8];
    uint8_t block[sizeof(g_key) + sizeof(g_words)];

    crypto_chacha20_djb(block, NULL, sizeof(block), g_key, nonce, 0);
    memcpy(g_key, block, sizeof(g_key));
    memcpy(g_words, block + sizeof(g_key), sizeof(g_words));
    crypto_wipe(block, sizeof(block));
    g_left = sizeof(g_words) / sizeof(g_words[0]);
}

Err NetRandInit(void)
{
    Handle rnd;
    TRY(FindService(RND_SERVICE, TIMEOUT_INFINITE, &rnd));
    Err rc = GetRandom(rnd, g_key, sizeof(g_key));
    CloseHandle(&rnd);
    return rc;
}

uint32_t NetRandU32(void)
{
    if (g_left == 0)
        Refill();
    uint32_t w = g_words[--g_left];
    g_words[g_left] = 0;
    return w;
}