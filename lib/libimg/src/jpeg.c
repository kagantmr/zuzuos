/**
 * @file
 * @brief JPEG decoding with LVGL's copy of TJpgDec, built here without the rest of LVGL.
 */

#include "decode.h"

#define LV_CONF_INCLUDE_SIMPLE
#include "lvgl.h"
#undef LV_USE_TJPGD
#define LV_USE_TJPGD 1
#include "src/libs/tjpgd/tjpgd.c"

#define POOL_BYTES 16384u

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
    Image *out;
} Job;

static size_t Read(JDEC *jd, uint8_t *buf, size_t n)
{
    Job *job = jd->device;
    size_t left = job->len - job->pos;
    n = n < left ? n : left;
    if (buf)
        memcpy(buf, job->data + job->pos, n);
    job->pos += n;
    return n;
}

static int Write(JDEC *jd, void *bitmap, JRECT *r)
{
    const Image *img = ((Job *)jd->device)->out;
    const uint8_t *src = bitmap;
    for (uint32_t y = r->top; y <= r->bottom; y++) {
        uint8_t *dst = img->rgb + ((((size_t)y * img->width) + r->left) * 3u);
        for (uint32_t x = r->left; x <= r->right; x++, src += 3, dst += 3) {
            dst[0] = src[2];
            dst[1] = src[1];
            dst[2] = src[0];
        }
    }
    return 1;
}

Err DecodeJpeg(const uint8_t *data, size_t len, Image *out)
{
    static uint8_t pool[POOL_BYTES] __attribute__((aligned(8)));
    Job job = {.data = data, .len = len, .out = out};
    JDEC jd;
    if (jd_prepare(&jd, Read, pool, sizeof(pool), &job) != JDR_OK)
        return ERR_MALFORMED;
    TRY(CreateImage(out, jd.width, jd.height));
    if (jd_decomp(&jd, Write, 0) != JDR_OK) {
        FreeImage(out);
        return ERR_MALFORMED;
    }
    return ZUZU_OK;
}
