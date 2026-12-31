/**
 * @file
 * @brief PNG decoding with LVGL's copy of LodePNG, built here without the rest of LVGL.
 *
 * LVGL's copy allocates and returns LVGL draw buffers; the macros below give it plain memory.
 */

#include "decode.h"

#include <stdlib.h>
#include <string.h>

#define LV_CONF_INCLUDE_SIMPLE
#include "lvgl.h"
#include "src/core/lv_global.h"

/** @brief A draw buffer and the memory its pixels are in. */
typedef struct {
    lv_draw_buf_t buf;
    Shm mem;
} Pixels;

static lv_draw_buf_t *NewPixels(uint32_t width, uint32_t height)
{
    Pixels *p = calloc(1, sizeof(*p));
    if (!p)
        return NULL;
    size_t size = (size_t)width * height * 4u;
    if (CreateSharedMemory(&p->mem, size) != ZUZU_OK) {
        free(p);
        return NULL;
    }
    p->buf.data = p->mem.ptr;
    p->buf.data_size = (uint32_t)size;
    return &p->buf;
}

static void FreePixels(lv_draw_buf_t *buf)
{
    Pixels *p = (Pixels *)buf;
    if (!p)
        return;
    FreeSharedMemory(&p->mem);
    free(p);
}

#define lv_malloc malloc
#define lv_realloc realloc
#define lv_free free
#define lv_memcpy memcpy
#define lv_memset memset
#define lv_strlen strlen
#define lv_draw_buf_create_ex(handlers, w, h, cf, stride) NewPixels((w), (h))
#define lv_draw_buf_destroy FreePixels
#define LODEPNG_NO_COMPILE_DISK
#define LODEPNG_NO_COMPILE_ENCODER
#define LODEPNG_NO_COMPILE_ANCILLARY_CHUNKS
#define LODEPNG_NO_COMPILE_ERROR_TEXT
#undef LV_USE_LODEPNG
#define LV_USE_LODEPNG 1
#include "src/libs/lodepng/lodepng.c"

static uint32_t Be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

Err DecodePng(const uint8_t *data, size_t len, Image *out)
{
    if (len < 24)
        return ERR_MALFORMED;
    TRY(CreateImage(out, Be32(data + 16), Be32(data + 20)));
    unsigned char *raw = NULL;
    unsigned w = 0;
    unsigned h = 0;
    unsigned error = lodepng_decode32(&raw, &w, &h, data, len);
    lv_draw_buf_t *buf = (lv_draw_buf_t *)raw;
    Err rc = error == 83 ? ERR_NOMEM : ZUZU_OK;
    if (rc == ZUZU_OK && (error || !buf || w != out->width || h != out->height))
        rc = ERR_MALFORMED;
    if (rc == ZUZU_OK) {
        const uint8_t *src = buf->data;
        uint8_t *dst = out->rgb;
        for (size_t i = (size_t)w * h; i > 0; i--, src += 4, dst += 3) {
            uint32_t a = src[3];
            for (int c = 0; c < 3; c++)
                dst[c] = (uint8_t)(((src[c] * a) + (255u * (255u - a))) / 255u);
        }
    } else {
        FreeImage(out);
    }
    FreePixels(buf);
    return rc;
}
