/**
 * @file
 * @brief Loading PNG, JPEG and BMP pictures and scaling them onto RGB565 pixels.
 *
 * The PNG and JPEG decoders are the ones LVGL carries. Progressive JPEGs are not supported.
 */

#ifndef IMG_IMAGE_H
#define IMG_IMAGE_H

#include <fs/fsd_client.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zuzu/shm.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Most pixels a picture may have. */
#define IMAGE_MAX_PIXELS (8u * 1024u * 1024u)

/** @brief A decoded picture. A zeroed Image is empty. */
typedef struct {
    uint32_t width;  /**< Width in pixels. */
    uint32_t height; /**< Height in pixels. */
    uint8_t *rgb;    /**< width * height pixels of red, green and blue bytes. */
    Shm mem;         /**< Memory they are in. */
} Image;

/**
 * @brief Tells from a file's name whether LoadImage() may be able to read it.
 *
 * @param[in] name File name or path.
 * @return true for .png, .jpg, .jpeg and .bmp in any case.
 */
bool IsImageName(const char *name);

/**
 * @brief Reads a picture from a file.
 *
 * @param[in,out] fs   File system connection.
 * @param[in]     path Path of the file.
 * @param[out]    out  Receives the picture; free it with FreeImage().
 * @return ZUZU_OK, ERR_MALFORMED if it is not a picture this library reads, ERR_OVERFLOW if it has
 *         more than IMAGE_MAX_PIXELS, or another error code; @p out is empty on failure.
 */
Err LoadImage(FsdConn *fs, const char *path, Image *out);

/**
 * @brief Decodes a picture in memory.
 *
 * @param[in]  data The file's bytes.
 * @param[in]  len  Number of bytes.
 * @param[out] out  Receives the picture; free it with FreeImage().
 * @return As LoadImage().
 */
Err DecodeImage(const void *data, size_t len, Image *out);

/**
 * @brief Makes an empty picture of a given size.
 *
 * @param[out] out    Receives the picture, all black.
 * @param[in]  width  Width in pixels.
 * @param[in]  height Height in pixels.
 * @return ZUZU_OK, ERR_MALFORMED if a side is 0, ERR_OVERFLOW if it is too large, or another error
 *         code.
 */
Err CreateImage(Image *out, uint32_t width, uint32_t height);

/**
 * @brief Frees a picture. Safe on an empty one.
 *
 * @param[in,out] img The picture; empty afterwards.
 */
void FreeImage(Image *img);

/** @brief Fixed-point 1.0 for ImageView. */
#define IMAGE_ONE 65536

/** @brief Which part of a picture DrawImage() shows. Source units are 1 / IMAGE_ONE pixels. */
typedef struct {
    int64_t x;           /**< Source position of the target's left edge. */
    int64_t y;           /**< Source position of the target's top edge. */
    int64_t step;        /**< Source distance between two target pixels: above IMAGE_ONE shrinks. */
    uint16_t background; /**< RGB565 colour where there is no picture. */
} ImageView;

/**
 * @brief The view that fills a target with the middle of a picture, cutting off what sticks out.
 *
 * @param[in] img    The picture.
 * @param[in] width  Target width in pixels.
 * @param[in] height Target height in pixels.
 * @return The view.
 */
ImageView GetCoverView(const Image *img, uint32_t width, uint32_t height);

/**
 * @brief Draws a picture, averaging when it shrinks, dithered to RGB565.
 *
 * @param[in]  img    The picture.
 * @param[in]  view   What to show.
 * @param[out] px     width * height RGB565 pixels.
 * @param[in]  width  Target width in pixels.
 * @param[in]  height Target height in pixels.
 */
void DrawImage(const Image *img, const ImageView *view, uint16_t *px, uint32_t width,
               uint32_t height);

#ifdef __cplusplus
}
#endif

#endif /* IMG_IMAGE_H */
