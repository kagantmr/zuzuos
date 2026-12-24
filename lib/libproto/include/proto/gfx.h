/**
 * @file
 * @brief gfxsvc protocol: the screen, shared by virtual terminals.
 *
 * Each client's session (proto/session.h) is a virtual terminal (VT), with a GfxShm page and both
 * doorbells. SESSION_START replies with a GfxInfo and a handle to the framebuffer.
 *
 * Only the active VT may draw and flip. Switching is cooperative: gfxsvc raises GFX_EVT_DEACTIVATE
 * for the active client, which stops drawing and answers GFX_DEACTIVATED (or is cut off after
 * GFX_SWITCH_TIMEOUT_MS), then GFX_EVT_ACTIVATE for the new one, which redraws everything.
 */

#ifndef PROTO_GFX_H
#define PROTO_GFX_H

#include <proto/input.h>
#include <proto/session.h>

/** @brief Service name of gfxsvc. */
#define GFX_SERVICE "/svc/gfx"

/** @brief Read the display's geometry; needs no session. ProtoRequest in, GfxInfo out. */
#define GFX_INFO PROTO_OP(PROTO_GFX, 1)
/** @brief Make another VT active; needs no session. GfxArgRequest in, ProtoReply out. */
#define GFX_SWITCH PROTO_OP(PROTO_GFX, 2)
/**
 * @brief Show another image: GfxArgRequest in, ProtoReply out.
 *
 * Scanout changes at the start of the next frame and the reply does not wait for it.
 * GFX_EVT_FLIPPED tells when the image shown before is free to draw into. ERR_BUSY if a flip is
 * pending or the caller is not the active VT.
 */
#define GFX_FLIP PROTO_OP(PROTO_GFX, 3)
/** @brief Turn GFX_EVT_VSYNC on or off (active VT only): GfxArgRequest in, ProtoReply out. */
#define GFX_VSYNC PROTO_OP(PROTO_GFX, 4)
/** @brief Answer GFX_EVT_DEACTIVATE: the caller stopped drawing. ProtoRequest in, ProtoReply out.
 */
#define GFX_DEACTIVATED PROTO_OP(PROTO_GFX, 5)

/** @brief Event: a frame was scanned out, while GFX_VSYNC is on. */
#define GFX_EVT_VSYNC (1u << 0)
/** @brief Event: a requested flip took effect. */
#define GFX_EVT_FLIPPED (1u << 1)
/** @brief Event: stop drawing and send GFX_DEACTIVATED. */
#define GFX_EVT_DEACTIVATE (1u << 2)
/** @brief Event: this VT is on screen again; redraw everything. */
#define GFX_EVT_ACTIVATE (1u << 3)
/** @brief Event: the input ring has new events. */
#define GFX_EVT_INPUT (1u << 4)

/** @brief Most clients at once; VTs are numbered 1 to this. */
#define GFX_MAX_VTS 8u
/** @brief How long the active client has to answer GFX_EVT_DEACTIVATE. */
#define GFX_SWITCH_TIMEOUT_MS 500u

/** @brief Pixel format: 16 bits, red in bits 15 to 11, green in 10 to 5, blue in 4 to 0. */
#define GFX_FMT_RGB565 1u

/** @brief A display's geometry. */
typedef struct {
    uint32_t width;      /**< Width in pixels. */
    uint32_t height;     /**< Height in pixels. */
    uint32_t stride;     /**< Bytes from one row to the next. */
    uint32_t format;     /**< A GFX_FMT_* value. */
    uint32_t images;     /**< Images in the framebuffer; 1 means no double buffering. */
    uint32_t image_size; /**< Bytes per image, a whole number of pages. */
} GfxMode;

/** @brief A request with one argument. */
typedef struct {
    uint32_t op;  /**< The op. */
    uint32_t arg; /**< GFX_SWITCH: VT. GFX_FLIP: image. GFX_VSYNC: 1 for on, 0 for off. */
} GfxArgRequest;
PROTO_REQUEST(GfxArgRequest);

/** @brief The answer to GFX_INFO and SESSION_START. */
typedef struct {
    Err status;      /**< ZUZU_OK, ERR_NOENT while there is no display, or another error. */
    uint32_t vt;     /**< SESSION_START: the caller's VT. GFX_INFO: the active VT, 0 if none. */
    uint32_t active; /**< SESSION_START: non-zero if the caller's VT is active. */
    GfxMode mode;    /**< The display. */
} GfxInfo;
PROTO_REPLY(GfxInfo);

/** @brief The page a session shares with gfxsvc. */
typedef struct {
    volatile uint32_t events; /**< GFX_EVT_* bits, set by gfxsvc and cleared by the client. */
    InputRing input;          /**< Input for this VT. */
} GfxShm;
PROTO_ASSERT(sizeof(GfxShm) <= 4096, "GfxShm must fit in one page");

#endif /* PROTO_GFX_H */
