/**
 * @file
 * @brief Input events: what they look like and how drivers send them.
 *
 * Input drivers send batches of events to gfxsvc with INPUT_PUSH. gfxsvc turns relative pointer
 * motion into an absolute position on the screen, handles Ctrl+Alt+F1 to F8 itself, and copies the
 * rest into the active client's InputRing. wm does the same for the window with the focus.
 */

#ifndef PROTO_INPUT_H
#define PROTO_INPUT_H

#include <proto/msg.h>
#include <zuzu/shm_ring.h>

/** @brief Service that takes INPUT_PUSH. */
#define INPUT_SERVICE "/svc/gfxdrv"

/** @brief Deliver events: InputPushRequest in, ProtoReply out. */
#define INPUT_PUSH PROTO_OP(PROTO_INPUT, 1)

/** @brief A key went down or up. @c code is a HID usage (dev/hid.h), @c value 1 or 0. */
#define INPUT_EV_KEY 1u
/** @brief Relative pointer motion. @c code is INPUT_REL_*, @c value the delta; Y grows downward. */
#define INPUT_EV_REL 2u
/** @brief A pointer button went down or up. @c code is INPUT_BTN_*, @c value 1 or 0. */
#define INPUT_EV_BTN 3u
/** @brief Absolute pointer position in pixels. @c code is INPUT_ABS_*. Never sent by drivers. */
#define INPUT_EV_ABS 4u
/** @brief Ends one report; everything since the previous one happened at once. */
#define INPUT_EV_SYN 5u

/** @brief Horizontal axis of INPUT_EV_REL. */
#define INPUT_REL_X 0u
/** @brief Vertical axis of INPUT_EV_REL. */
#define INPUT_REL_Y 1u
/** @brief Horizontal axis of INPUT_EV_ABS. */
#define INPUT_ABS_X 0u
/** @brief Vertical axis of INPUT_EV_ABS. */
#define INPUT_ABS_Y 1u
/** @brief Left pointer button. */
#define INPUT_BTN_LEFT 0u
/** @brief Right pointer button. */
#define INPUT_BTN_RIGHT 1u
/** @brief Middle pointer button. */
#define INPUT_BTN_MIDDLE 2u

/** @brief One input event. */
typedef struct {
    uint16_t type;     /**< An INPUT_EV_* value. */
    uint16_t code;     /**< Key, axis or button, depending on @c type. */
    int32_t value;     /**< State or delta, depending on @c type. */
    uint32_t time_ms;  /**< Uptime in milliseconds when the event happened. */
    uint32_t reserved; /**< Zero. */
} InputEvent;
PROTO_ASSERT(sizeof(InputEvent) == 16, "InputEvent must stay a power of two");

/** @brief Most events in one INPUT_PUSH. */
#define INPUT_PUSH_MAX 16u

/** @brief An INPUT_PUSH request; it may end after the last event. */
typedef struct {
    uint32_t op;                   /**< INPUT_PUSH. */
    uint32_t count;                /**< Events in @c ev. */
    InputEvent ev[INPUT_PUSH_MAX]; /**< The events, oldest first. */
} InputPushRequest;
PROTO_REQUEST(InputPushRequest);

/** @brief Bytes of event data in an InputRing; a power of two. */
#define INPUT_RING_BYTES 2048u

/** @brief A ring of events from a service to one client. */
typedef struct {
    ShmRingHdr hdr;                 /**< Ring counters. */
    uint8_t data[INPUT_RING_BYTES]; /**< Whole InputEvents only. */
} InputRing;

#endif /* PROTO_INPUT_H */
