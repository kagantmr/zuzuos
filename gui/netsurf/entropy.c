/**
 * @file
 * @brief getentropy() from rndsvc, which expat seeds its hash tables with.
 */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

#include <msg/client.h>
#include <rnd/rnd.h>

/**
 * @brief Fills a buffer with random bytes.
 *
 * @param[out] buf Receives them.
 * @param[in]  len How many; at most 256.
 * @return 0, or -1 with errno set.
 */
int getentropy(void *buf, size_t len)
{
    static Handle port = HANDLE_NONE;
    if (len > 256) {
        errno = EIO;
        return -1;
    }
    if (port < 0)
        (void)FindService(RND_SERVICE, TIMEOUT_POLL, &port);
    uint8_t *p = buf;
    while (port >= 0 && len > 0) {
        size_t n = len < RND_DATA_MAX ? len : RND_DATA_MAX;
        if (GetRandom(port, p, n) != ZUZU_OK)
            break;
        p += n;
        len -= n;
    }
    if (len == 0)
        return 0;
    errno = EIO;
    return -1;
}
