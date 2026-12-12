/**
 * @file reasm.h
 *
 * @brief IPv4 reassembly of fragmented datagrams addressed to netd.
 */

#ifndef NETD_NET_REASM_H
#define NETD_NET_REASM_H

#include "../common/globals.h"
#include <stdint.h>

/** @brief Largest datagram, header excluded, that reassembly rebuilds. */
#define REASM_DGRAM_MAX 16384u
/** @brief Most bytes held across all unfinished datagrams. */
#define REASM_TOTAL_MAX 65536u
/** @brief Unfinished datagrams held at once. */
#define REASM_CTX_MAX 8
/** @brief Time from a datagram's first fragment until it is given up. */
#define REASM_TIMEOUT_MS 30000u

/**
 * @brief Feeds one fragment of a datagram addressed to netd.
 * @param pkt The fragment, from its IP header; its header checksum is already verified.
 * @param len Bytes of @p pkt covered by its total_length.
 * @param out_len Set to the whole datagram's length when it completes.
 * @return The whole datagram (header and payload, unfragmented) for the caller to free(), or NULL
 *         while fragments are missing or the fragment was dropped.
 */
uint8_t *ReasmInput(const uint8_t *pkt, uint16_t len, uint16_t *out_len);

/**
 * @brief Bytes held by unfinished datagrams.
 * @return Sum of their buffer sizes; 0 when nothing is pending.
 */
uint32_t ReasmBytes(void);

#endif
