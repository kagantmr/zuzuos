#include "ipv4/reasm.h"
#include "core/timer.h"
#include "ipv4/icmp.h"
#include "ipv4/ip.h"
#include <convert.h>
#include <malloc.h>
#include <string.h>
#include <util/log.h>

/** @brief 8-byte blocks in the largest datagram. */
#define REASM_BLOCKS (REASM_DGRAM_MAX / 8)

/** @brief One datagram being rebuilt, keyed by (src, dst, id, proto). */
typedef struct {
    bool used;                       /**< Slot holds a datagram. */
    Ipv4Addr src;                    /**< Source address of the datagram. */
    Ipv4Addr dst;                    /**< Destination address of the datagram. */
    uint16_t id;                     /**< IP identification, network byte order. */
    uint8_t proto;                   /**< IP protocol. */
    uint8_t hdr_len;                 /**< Length of hdr; 0 until fragment 0 arrives. */
    uint8_t hdr[60];                 /**< IP header of fragment 0. */
    uint8_t *buf;                    /**< Payload bytes received so far, at their offsets. */
    uint16_t cap;                    /**< Bytes allocated in buf. */
    uint16_t total;                  /**< Payload length, known once the last fragment arrives. */
    bool have_last;                  /**< The fragment with MF clear has arrived. */
    uint32_t start_ms;               /**< When the first fragment arrived. */
    uint8_t have[REASM_BLOCKS / 8];  /**< One bit per 8-byte payload block received. */
    Timer timer;                     /**< Fires REASM_TIMEOUT_MS after start_ms. */
} ReasmCtx;

/** @brief Datagrams being rebuilt. */
static ReasmCtx ctxs[REASM_CTX_MAX];
/** @brief Sum of cap over all used contexts. */
static uint32_t reasm_bytes;

uint32_t ReasmBytes(void) { return reasm_bytes; }

/** @brief Frees @p c and its buffer and disarms its timer. */
static void CtxFree(ReasmCtx *c)
{
    TimerCancel(&c->timer);
    free(c->buf);
    reasm_bytes -= c->cap;
    memset(c, 0, sizeof(*c));
}

/** @brief Oldest used context other than @p except, or NULL. */
static ReasmCtx *CtxOldest(const ReasmCtx *except)
{
    ReasmCtx *old = NULL;
    for (int i = 0; i < REASM_CTX_MAX; i++) {
        ReasmCtx *c = &ctxs[i];
        if (c->used && c != except && (!old || (int32_t)(c->start_ms - old->start_ms) < 0))
            old = c;
    }
    return old;
}

/** @brief Gives up on a datagram: ICMP time exceeded (code 1) if fragment 0 arrived. */
static void ReasmTimeout(void *arg)
{
    ReasmCtx *c = arg;
    if (c->hdr_len) {
        uint8_t orig[60 + 8];
        uint16_t n = MIN(8, c->cap);
        memcpy(orig, c->hdr, c->hdr_len);
        memcpy(orig + c->hdr_len, c->buf, n);
        IcmpSendError(ICMP_TIME_EXCEEDED, ICMP_TIME_EXCEEDED_REASM, 0, orig,
                      (uint16_t)(c->hdr_len + n));
    }
    LOG_DEBUG(LOG_TAG, "reassembly of id %u from %u.%u.%u.%u timed out", ntohs(c->id),
              IP4(c->src));
    CtxFree(c);
}

/** @brief Context for the datagram, made if new; NULL if it cannot be. */
static ReasmCtx *CtxFind(const IpHeader *ip)
{
    ReasmCtx *free_slot = NULL;
    for (int i = 0; i < REASM_CTX_MAX; i++) {
        ReasmCtx *c = &ctxs[i];
        if (!c->used) {
            if (!free_slot)
                free_slot = c;
            continue;
        }
        if (c->src == ip->src_ip && c->dst == ip->dst_ip && c->id == ip->identification &&
            c->proto == ip->protocol)
            return c;
    }
    ReasmCtx *c = free_slot;
    if (!c) {
        c = CtxOldest(NULL);
        CtxFree(c);
    }
    c->used = true;
    c->src = ip->src_ip;
    c->dst = ip->dst_ip;
    c->id = ip->identification;
    c->proto = ip->protocol;
    c->start_ms = NetNowMs();
    TimerArm(&c->timer, c->start_ms + REASM_TIMEOUT_MS, ReasmTimeout, c);
    return c;
}

/** @brief Grows @p c's buffer to @p end bytes, evicting older datagrams past REASM_TOTAL_MAX. */
static bool CtxGrow(ReasmCtx *c, uint16_t end)
{
    if (end <= c->cap)
        return true;
    uint32_t grow = end - c->cap;
    while (reasm_bytes + grow > REASM_TOTAL_MAX) {
        ReasmCtx *victim = CtxOldest(c);
        if (!victim)
            return false;
        CtxFree(victim);
    }
    uint8_t *nb = realloc(c->buf, end);
    if (!nb)
        return false;
    c->buf = nb;
    c->cap = end;
    reasm_bytes += grow;
    return true;
}

/** @brief Whether any block in [@p first, @p last) is already held. */
static bool BlocksAny(const ReasmCtx *c, uint32_t first, uint32_t last)
{
    for (uint32_t b = first; b < last; b++)
        if (c->have[b / 8] & (1u << (b % 8)))
            return true;
    return false;
}

/** @brief Marks blocks [@p first, @p last) as held. */
static void BlocksSet(ReasmCtx *c, uint32_t first, uint32_t last)
{
    for (uint32_t b = first; b < last; b++)
        c->have[b / 8] |= (uint8_t)(1u << (b % 8));
}

/** @brief Whether every block of the datagram has arrived. */
static bool CtxComplete(const ReasmCtx *c)
{
    if (!c->have_last || !c->hdr_len)
        return false;
    uint32_t blocks = (c->total + 7u) / 8u;
    for (uint32_t b = 0; b < blocks; b++)
        if (!(c->have[b / 8] & (1u << (b % 8))))
            return false;
    return true;
}

uint8_t *ReasmInput(const uint8_t *pkt, uint16_t len, uint16_t *out_len)
{
    const IpHeader *ip = (const IpHeader *)pkt;
    uint8_t hlen = (ip->version_ihl & 0x0F) * 4;
    uint16_t frag = ntohs(ip->flags_fragment_offset);
    uint32_t off = (uint32_t)(frag & IP_FRAG_OFFSET_MASK) * 8u;
    bool mf = frag & IP_FLAG_MF;
    if (len <= hlen)
        return NULL;
    uint32_t n = len - hlen;
    uint32_t end = off + n;
    if ((mf && (n & 7u)) || end > REASM_DGRAM_MAX)
        return NULL;

    ReasmCtx *c = CtxFind(ip);
    if (!c)
        return NULL;

    bool bad = BlocksAny(c, off / 8u, (end + 7u) / 8u);
    if (!mf)
        bad |= c->have_last || c->cap > end;
    else
        bad |= c->have_last && end > c->total;
    if (bad || !CtxGrow(c, (uint16_t)end)) {
        CtxFree(c);
        return NULL;
    }

    memcpy(c->buf + off, pkt + hlen, n);
    BlocksSet(c, off / 8u, (end + 7u) / 8u);
    if (off == 0) {
        memcpy(c->hdr, pkt, hlen);
        c->hdr_len = hlen;
    }
    if (!mf) {
        c->total = (uint16_t)end;
        c->have_last = true;
    }
    if (!CtxComplete(c))
        return NULL;

    uint16_t whole = (uint16_t)(c->hdr_len + c->total);
    uint8_t *out = malloc(whole);
    if (out) {
        memcpy(out, c->hdr, c->hdr_len);
        memcpy(out + c->hdr_len, c->buf, c->total);
        IpHeader *h = (IpHeader *)out;
        h->total_length = htons(whole);
        h->flags_fragment_offset = 0;
        h->header_checksum = 0;
        h->header_checksum = htons(InetChecksum(out, c->hdr_len));
        *out_len = whole;
    }
    CtxFree(c);
    return out;
}
