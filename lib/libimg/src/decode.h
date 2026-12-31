/**
 * @file
 * @brief The decoders behind DecodeImage().
 */

#ifndef IMG_DECODE_H
#define IMG_DECODE_H

#include <img/image.h>

/** @brief Decodes a PNG; transparent parts become white. As DecodeImage(). */
Err DecodePng(const uint8_t *data, size_t len, Image *out);

/** @brief Decodes a baseline JPEG. As DecodeImage(). */
Err DecodeJpeg(const uint8_t *data, size_t len, Image *out);

#endif /* IMG_DECODE_H */
