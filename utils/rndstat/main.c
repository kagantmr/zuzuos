/**
 * @file
 * @brief rndstat: show how rndsvc is seeded and what has fed it.
 */

#include <msg/client.h>
#include <rnd/rnd.h>
#include <stdio.h>
#include <zuzu/uptime.h>

static const char *const level_names[] = {"none", "weak", "strong"};
static const char *const source_names[RND_SRC_COUNT] = {NULL, "hardware", "jitter", "boot"};

/** @brief Whole seconds between uptime @p then_ms and @p now_ms. */
static unsigned long Ago(uint64_t now_ms, uint64_t then_ms)
{
    return now_ms > then_ms ? (unsigned long)((now_ms - then_ms) / 1000u) : 0;
}

int main(void)
{
    Handle port;
    if (FindService(RND_SERVICE, TIMEOUT_POLL, &port) != ZUZU_OK) {
        printf("rndstat: rndsvc is not running\n");
        return 1;
    }

    RndStatusReply st;
    Err rc = GetRandomStatus(port, &st);
    if (rc != ZUZU_OK) {
        printf("rndstat: %s\n", StrToError(rc));
        return 1;
    }

    uint64_t now = GetUptimeMs();
    printf("level     %s\n",
           st.level < sizeof(level_names) / sizeof(level_names[0]) ? level_names[st.level] : "?");
    if (st.reseeds)
        printf("reseeds   %lu, last %lu s ago, %lu bits towards the next\n",
               (unsigned long)st.reseeds, Ago(now, st.reseed_ms), (unsigned long)st.hw_bits);
    printf("served    %llu requests, %llu bytes\n", (unsigned long long)st.gets,
           (unsigned long long)st.bytes_out);
    for (uint32_t i = 1; i < RND_SRC_COUNT; i++) {
        const RndSourceStatus *s = &st.source[i];
        if (s->adds)
            printf("%-9s %lu additions, %lu bytes, last %lu s ago\n", source_names[i],
                   (unsigned long)s->adds, (unsigned long)s->bytes, Ago(now, s->last_ms));
        else
            printf("%-9s nothing\n", source_names[i]);
    }
    return 0;
}
