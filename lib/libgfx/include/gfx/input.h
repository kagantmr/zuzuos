/**
 * @file
 * @brief Sending input events, and the rings they travel in.
 */

#ifndef GFX_INPUT_H
#define GFX_INPUT_H

#include <proto/input.h>
#include <stdbool.h>
#include <zuzu/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief An input driver's events on their way to gfxsvc. Starts zeroed. */
typedef struct {
    Handle port;          /**< gfxsvc, once found. */
    bool found;           /**< @c port is valid. */
    InputPushRequest req; /**< Events not sent yet. */
} InputSender;

/**
 * @brief Queues one event, sending the queue first if it is full.
 *
 * @param[in,out] s     Sender.
 * @param[in]     type  An INPUT_EV_* value.
 * @param[in]     code  Key, axis or button.
 * @param[in]     value State or delta.
 */
void SendInput(InputSender *s, uint16_t type, uint16_t code, int32_t value);

/**
 * @brief Sends the queued events. They are dropped if nobody takes them.
 *
 * @param[in,out] s Sender.
 */
void FlushInput(InputSender *s);

/**
 * @brief Takes whole events out of a ring.
 *
 * @param[in,out] ring The ring.
 * @param[out]    out  Receives up to @p max events.
 * @param[in]     max  Room in @p out.
 * @return The number of events read.
 */
uint32_t ReadInputRing(InputRing *ring, InputEvent *out, uint32_t max);

/** @brief The service's end of an InputRing. The client can write to the ring but not to this. */
typedef struct {
    InputRing *ring; /**< The ring, or NULL. */
    uint32_t head;   /**< Bytes ever written. */
} InputWriter;

/**
 * @brief Empties a ring and prepares to write to it.
 *
 * @param[out] w    Writer.
 * @param[in]  ring The ring.
 */
void InitInputWriter(InputWriter *w, InputRing *ring);

/**
 * @brief Adds one event to a ring.
 *
 * @param[in,out] w  Writer.
 * @param[in]     ev The event.
 * @return true if it was added, false if the ring is full.
 */
bool WriteInput(InputWriter *w, const InputEvent *ev);

#ifdef __cplusplus
}
#endif

#endif /* GFX_INPUT_H */
