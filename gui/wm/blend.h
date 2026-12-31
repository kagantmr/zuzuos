#ifndef WM_BLEND_H
#define WM_BLEND_H

#include <stdint.h>
#include <string.h>

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

/** @brief Mixes two RGB565 colours; @p a runs from 0 (all @p dst) to 32 (all @p src). */
static inline uint16_t Mix16(uint16_t dst, uint16_t src, uint32_t a)
{
    uint32_t d = (dst | ((uint32_t)dst << 16)) & 0x07E0F81FU;
    uint32_t s = (src | ((uint32_t)src << 16)) & 0x07E0F81FU;
    uint32_t r = (((s * a) + (d * (32U - a)) + 0x02008010U) >> 5) & 0x07E0F81FU;
    return (uint16_t)(r | (r >> 16));
}

/** @brief An opacity of 0 to 255 on Mix16()'s scale. */
static inline uint32_t Alpha32(uint32_t opacity) { return (opacity + 4U) >> 3; }

#ifdef __ARM_NEON
/** @brief Mix16() on eight pixels, each with its own @p a. */
static inline uint16x8_t Mix16x8(uint16x8_t dst, uint16x8_t src, uint16x8_t a)
{
    const uint16x8_t low5 = vdupq_n_u16(0x1F);
    uint16x8_t dr = vshrq_n_u16(dst, 11);
    uint16x8_t dg = vshrq_n_u16(vshlq_n_u16(dst, 5), 10);
    uint16x8_t db = vandq_u16(dst, low5);
    uint16x8_t sr = vshrq_n_u16(src, 11);
    uint16x8_t sg = vshrq_n_u16(vshlq_n_u16(src, 5), 10);
    uint16x8_t sb = vandq_u16(src, low5);
    uint16x8_t r = vrshrq_n_u16(vmlaq_u16(vshlq_n_u16(dr, 5), vsubq_u16(sr, dr), a), 5);
    uint16x8_t g = vrshrq_n_u16(vmlaq_u16(vshlq_n_u16(dg, 5), vsubq_u16(sg, dg), a), 5);
    uint16x8_t b = vrshrq_n_u16(vmlaq_u16(vshlq_n_u16(db, 5), vsubq_u16(sb, db), a), 5);
    return vsliq_n_u16(vsliq_n_u16(b, g, 5), r, 11);
}

/** @brief Blends as many whole groups of 16 pixels as fit in @p n and returns how many pixels that was. */
static inline int32_t BlendRow16(uint16_t *dst, const uint16_t *src, const uint8_t *alpha, int32_t n)
{
    int32_t x = 0;
    for (; x + 16 <= n; x += 16) {
        uint8x16_t a = vld1q_u8(alpha + x);
        uint64x2_t bits = vreinterpretq_u64_u8(a);
        uint64_t lo = vgetq_lane_u64(bits, 0);
        uint64_t hi = vgetq_lane_u64(bits, 1);
        if ((lo | hi) == 0)
            continue;
        uint16x8_t s0 = vld1q_u16(src + x);
        uint16x8_t s1 = vld1q_u16(src + x + 8);
        if ((lo & hi) != UINT64_MAX) {
            uint16x8_t a0 = vrshrq_n_u16(vmovl_u8(vget_low_u8(a)), 3);
            uint16x8_t a1 = vrshrq_n_u16(vmovl_u8(vget_high_u8(a)), 3);
            s0 = Mix16x8(vld1q_u16(dst + x), s0, a0);
            s1 = Mix16x8(vld1q_u16(dst + x + 8), s1, a1);
        }
        vst1q_u16(dst + x, s0);
        vst1q_u16(dst + x + 8, s1);
    }
    return x;
}
#endif

/** @brief Blends @p n pixels with their own opacities. */
static inline void BlendRow(uint16_t *dst, const uint16_t *src, const uint8_t *alpha, int32_t n)
{
    int32_t x = 0;
#ifdef __ARM_NEON
    x = BlendRow16(dst, src, alpha, n);
#endif
    while (x < n) {
        uint32_t a = alpha[x];
        int32_t end = x + 1;
        while (end < n && alpha[end] == a)
            end++;
        a = Alpha32(a);
        if (a == 32U)
            memcpy(dst + x, src + x, (size_t)(end - x) * sizeof(uint16_t));
        else if (a != 0)
            for (int32_t i = x; i < end; i++)
                dst[i] = Mix16(dst[i], src[i], a);
        x = end;
    }
}

/** @brief Blends @p n pixels with one opacity. */
static inline void BlendRowFlat(uint16_t *dst, const uint16_t *src, int32_t n, uint32_t opacity)
{
    uint32_t a = Alpha32(opacity);
    if (a == 32U) {
        memcpy(dst, src, (size_t)n * sizeof(uint16_t));
        return;
    }
    int32_t i = 0;
#ifdef __ARM_NEON
    uint16x8_t a8 = vdupq_n_u16((uint16_t)a);
    for (; i + 8 <= n; i += 8)
        vst1q_u16(dst + i, Mix16x8(vld1q_u16(dst + i), vld1q_u16(src + i), a8));
#endif
    for (; i < n; i++)
        dst[i] = Mix16(dst[i], src[i], a);
}

/** @brief Blends one colour over @p n pixels; @p a is on Mix16()'s scale. */
static inline void BlendColor(uint16_t *dst, uint16_t color, int32_t n, uint32_t a)
{
    int32_t i = 0;
#ifdef __ARM_NEON
    uint16x8_t c8 = vdupq_n_u16(color);
    uint16x8_t a8 = vdupq_n_u16((uint16_t)a);
    for (; i + 8 <= n; i += 8)
        vst1q_u16(dst + i, Mix16x8(vld1q_u16(dst + i), c8, a8));
#endif
    for (; i < n; i++)
        dst[i] = Mix16(dst[i], color, a);
}

#endif /* WM_BLEND_H */
