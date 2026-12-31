/**
 * @file
 * @brief Loading and drawing pictures.
 */

#include "decode.h"

#include <string.h>
#include <zuzu/zuzu.h>

Err CreateImage(Image *out, uint32_t width, uint32_t height)
{
    *out = (Image){0};
    if (width == 0 || height == 0)
        return ERR_MALFORMED;
    if ((uint64_t)width * height > IMAGE_MAX_PIXELS)
        return ERR_OVERFLOW;
    TRY(CreateSharedMemory(&out->mem, (size_t)width * height * 3u));
    out->width = width;
    out->height = height;
    out->rgb = out->mem.ptr;
    return ZUZU_OK;
}

void FreeImage(Image *img)
{
    FreeSharedMemory(&img->mem);
    *img = (Image){0};
}

static uint32_t Le16(const uint8_t *p) { return p[0] | ((uint32_t)p[1] << 8); }

static uint32_t Le32(const uint8_t *p) { return Le16(p) | (Le16(p + 2) << 16); }

/** @brief Decodes an uncompressed BMP of 24 or 32 bits per pixel. */
static Err DecodeBmp(const uint8_t *data, size_t len, Image *out)
{
    if (len < 54)
        return ERR_MALFORMED;
    uint32_t offset = Le32(data + 10);
    int32_t width = (int32_t)Le32(data + 18);
    int32_t height = (int32_t)Le32(data + 22);
    uint32_t bits = Le16(data + 28);
    uint32_t compression = Le32(data + 30);
    bool top_down = height < 0;
    if (width <= 0 || height == INT32_MIN || (bits != 24 && bits != 32) ||
        (compression != 0 && !(compression == 3 && bits == 32)))
        return ERR_MALFORMED;
    uint32_t h = (uint32_t)(top_down ? -height : height);
    TRY(CreateImage(out, (uint32_t)width, h));
    size_t bytes = bits / 8u;
    size_t stride = (((size_t)width * bytes) + 3u) & ~(size_t)3u;
    if (offset > len || (uint64_t)stride * h > len - offset) {
        FreeImage(out);
        return ERR_MALFORMED;
    }
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *src = data + offset + (stride * (top_down ? y : h - 1u - y));
        uint8_t *dst = out->rgb + ((size_t)y * out->width * 3u);
        for (uint32_t x = 0; x < out->width; x++, src += bytes, dst += 3) {
            dst[0] = src[2];
            dst[1] = src[1];
            dst[2] = src[0];
        }
    }
    return ZUZU_OK;
}

Err DecodeImage(const void *data, size_t len, Image *out)
{
    const uint8_t *p = data;
    *out = (Image){0};
    if (len >= 8 && memcmp(p, "\x89PNG\r\n\x1a\n", 8) == 0)
        return DecodePng(p, len, out);
    if (len >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF)
        return DecodeJpeg(p, len, out);
    if (len >= 2 && p[0] == 'B' && p[1] == 'M')
        return DecodeBmp(p, len, out);
    return ERR_MALFORMED;
}

Err LoadImage(FsdConn *fs, const char *path, Image *out)
{
    *out = (Image){0};
    Handle obj = HANDLE_NONE;
    size_t len = 0;
    TRY(ReadImageFile(fs, path, &obj, &len));
    Shm file;
    Err rc = MapSharedMemory(&file, obj, PROT_READ);
    if (rc != ZUZU_OK) {
        SysCloseHandle(obj);
        return rc;
    }
    rc = DecodeImage(file.ptr, len, out);
    FreeSharedMemory(&file);
    return rc;
}

ImageView GetCoverView(const Image *img, uint32_t width, uint32_t height)
{
    int64_t sx = (int64_t)img->width * IMAGE_ONE / width;
    int64_t sy = (int64_t)img->height * IMAGE_ONE / height;
    ImageView v = {.step = sx < sy ? sx : sy};
    if (v.step < 1)
        v.step = 1;
    v.x = (((int64_t)img->width * IMAGE_ONE) - (v.step * width)) / 2;
    v.y = (((int64_t)img->height * IMAGE_ONE) - (v.step * height)) / 2;
    return v;
}

/** @brief Rounds an 8-bit channel to @p bits, spreading the error with threshold @p t of 16. */
static uint32_t Dither(uint32_t v, uint32_t bits, uint32_t t)
{
    v += (t << (8u - bits)) >> 4;
    return (v > 255u ? 255u : v) >> (8u - bits);
}

void DrawImage(const Image *img, const ImageView *view, uint16_t *px, uint32_t width,
               uint32_t height)
{
    static const uint8_t kBayer[4][4] = {
        {0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    int64_t w = (int64_t)img->width * IMAGE_ONE;
    int64_t h = (int64_t)img->height * IMAGE_ONE;
    for (uint32_t y = 0; y < height; y++) {
        int64_t sy = view->y + (view->step * y);
        for (uint32_t x = 0; x < width; x++, px++) {
            int64_t sx = view->x + (view->step * x);
            if (sx < 0 || sy < 0 || sx >= w || sy >= h) {
                *px = view->background;
                continue;
            }
            uint32_t x0 = (uint32_t)(sx / IMAGE_ONE);
            uint32_t y0 = (uint32_t)(sy / IMAGE_ONE);
            uint32_t x1 = (uint32_t)((sx + view->step) / IMAGE_ONE);
            uint32_t y1 = (uint32_t)((sy + view->step) / IMAGE_ONE);
            x1 = x1 <= x0 ? x0 + 1u : x1 > img->width ? img->width : x1;
            y1 = y1 <= y0 ? y0 + 1u : y1 > img->height ? img->height : y1;
            uint32_t r = 0;
            uint32_t g = 0;
            uint32_t b = 0;
            for (uint32_t j = y0; j < y1; j++) {
                const uint8_t *s = img->rgb + ((((size_t)j * img->width) + x0) * 3u);
                for (uint32_t i = x0; i < x1; i++, s += 3) {
                    r += s[0];
                    g += s[1];
                    b += s[2];
                }
            }
            uint32_t n = (x1 - x0) * (y1 - y0);
            uint32_t t = kBayer[y & 3u][x & 3u];
            *px = (uint16_t)((Dither(r / n, 5, t) << 11) |
                             (Dither(g / n, 6, t) << 5) |
                             Dither(b / n, 5, t));
        }
    }
}
