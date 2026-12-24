/**
 * @file
 * @brief rndsvc protocol: random numbers.
 */

#ifndef PROTO_RND_H
#define PROTO_RND_H

#include <proto/msg.h>

/** @brief Service name of rndsvc. */
#define RND_SERVICE "/svc/rnd"

/** @brief Add entropy: RndAddRequest in, ProtoReply out. */
#define RND_ADD PROTO_OP(PROTO_RND, 1)
/** @brief Get random bytes: RndGetRequest in, RndGetReply out. Waits for the first seed. */
#define RND_GET PROTO_OP(PROTO_RND, 2)
/** @brief Get the seed level and counters: ProtoRequest in, RndStatusReply out. */
#define RND_STATUS PROTO_OP(PROTO_RND, 3)

/** @brief Most bytes one request can add or get. */
#define RND_DATA_MAX 256u

/** @brief Where entropy comes from. */
typedef enum {
    RND_SRC_HW = 1,     /**< A hardware random number generator. */
    RND_SRC_JITTER = 2, /**< Timing jitter. */
    RND_SRC_BOOT = 3,   /**< Values that only tell machines apart, such as the MAC and uptime. */
    RND_SRC_COUNT       /**< One more than the highest source, for arrays indexed by source. */
} RndSource;

/** @brief How well rndsvc is seeded. */
typedef enum {
    RND_LEVEL_NONE,   /**< Not seeded: RND_GET waits. */
    RND_LEVEL_WEAK,   /**< Seeded from software sources only. */
    RND_LEVEL_STRONG, /**< Seeded from a hardware source. */
} RndLevel;

/** @brief An RND_ADD request; send only the bytes of @c data that are used. */
typedef struct {
    uint32_t op;                /**< RND_ADD. */
    uint32_t source;            /**< An RndSource. */
    uint32_t credit;            /**< Entropy claimed for @c data, in bits, at most 8 per byte. */
    uint32_t len;               /**< Bytes used in @c data. */
    uint8_t data[RND_DATA_MAX]; /**< Bytes to mix in. */
} RndAddRequest;
PROTO_REQUEST(RndAddRequest);

/** @brief An RND_GET request. */
typedef struct {
    uint32_t op;  /**< RND_GET. */
    uint32_t len; /**< Bytes wanted, at most RND_DATA_MAX. */
} RndGetRequest;
PROTO_REQUEST(RndGetRequest);

/** @brief An RND_GET reply; only @c len bytes of @c data are sent. */
typedef struct {
    Err status;                 /**< ZUZU_OK, or an error code. */
    uint32_t len;               /**< Bytes in @c data. */
    uint8_t data[RND_DATA_MAX]; /**< Random bytes. */
} RndGetReply;
PROTO_REPLY(RndGetReply);

/** @brief What one entropy source has contributed. */
typedef struct {
    uint64_t last_ms; /**< Uptime of the latest addition, in milliseconds. */
    uint32_t adds;    /**< Additions so far. */
    uint32_t bytes;   /**< Bytes added so far. */
} RndSourceStatus;

/** @brief An RND_STATUS reply. */
typedef struct {
    Err status;                            /**< ZUZU_OK. */
    uint32_t level;                        /**< An RndLevel. */
    uint32_t reseeds;                      /**< Times the key was made afresh. */
    uint32_t hw_bits;                      /**< Hardware credit towards the next reseed. */
    uint64_t reseed_ms;                    /**< Uptime of the latest reseed, in milliseconds. */
    uint64_t gets;                         /**< RND_GET calls answered with bytes. */
    uint64_t bytes_out;                    /**< Random bytes handed out. */
    RndSourceStatus source[RND_SRC_COUNT]; /**< Contributions, indexed by RndSource. */
} RndStatusReply;
PROTO_REPLY(RndStatusReply);

#endif /* PROTO_RND_H */
