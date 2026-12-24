/**
 * @file
 * @brief Event loop: one place where a program waits for calls, interrupts, doorbells and timers.
 */

#ifndef LOOP_LOOP_H
#define LOOP_LOOP_H

#include <stdbool.h>
#include <stdint.h>
#include <zuzu/handle.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Most sources one loop can hold. */
#define LOOP_MAX_SOURCES 31

/**
 * @brief Function a loop calls. It may be called when nothing has changed.
 *
 * @param[in] ctx Pointer given when it was added.
 */
typedef void (*LoopFn)(void *ctx);

/** @brief A source's callback. */
typedef struct {
    LoopFn fn; /**< Function to call, or NULL for an unused slot. */
    void *ctx; /**< Its argument. */
} LoopSource;

/** @brief A one-shot timer, stored by its owner. Zero it before first use. */
typedef struct LoopTimer {
    struct LoopTimer *next; /**< Next armed timer. */
    uint64_t due_ms;        /**< Uptime it fires at, in milliseconds. */
    LoopFn fn;              /**< Function to call. */
    void *ctx;              /**< Its argument. */
    bool armed;             /**< It is waiting to fire. */
} LoopTimer;

/** @brief An event loop. */
typedef struct {
    Handle event;                         /**< Event everything is bound to. */
    LoopSource sources[LOOP_MAX_SOURCES]; /**< Callbacks, indexed by event bit. */
    uint32_t used;                        /**< Bits taken. */
    uint32_t bound;                       /**< Bits ever bound to an object. */
    LoopSource after;                     /**< Called at the end of every pass. */
    LoopTimer *timers;                    /**< Armed timers, soonest first. */
    bool stopped;                         /**< StopLoop() was called. */
    Err result;                           /**< What RunLoop() returns. */
} Loop;

/**
 * @brief Prepares a loop.
 *
 * @param[out] loop Loop to set up.
 * @return ZUZU_OK, or an error code.
 */
Err InitLoop(Loop *loop);

/**
 * @brief Calls a function whenever an object raises its event.
 *
 * @param[in]  loop Loop.
 * @param[in]  type What to watch for: EVENT_PORT, EVENT_IRQ, EVENT_TASK, EVENT_SPACE or
 *                  EVENT_EVENT.
 * @param[in]  obj  Object to watch; stays the caller's.
 * @param[in]  fn   Function to call.
 * @param[in]  ctx  Its argument.
 * @param[out] bit  Receives the source's event bit; may be NULL.
 * @return ZUZU_OK, ERR_BUSY if the loop is full, or another error code.
 */
Err AddLoopSource(Loop *loop, EventType type, Handle obj, LoopFn fn, void *ctx, uint32_t *bit);

/**
 * @brief Takes a free bit for binding to objects outside AddLoopSource().
 *
 * @param[in]  loop Loop.
 * @param[in]  fn   Function to call when it is raised.
 * @param[in]  ctx  Its argument.
 * @param[out] bit  Receives the bit.
 * @return ZUZU_OK, or ERR_BUSY if no bit is free.
 */
Err ReserveLoopBit(Loop *loop, LoopFn fn, void *ctx, uint32_t *bit);

/**
 * @brief Reserves a bit for another task or program to signal.
 *
 * @param[in]  loop Loop.
 * @param[in]  fn   Function to call when it is signalled.
 * @param[in]  ctx  Its argument.
 * @param[out] bit  Receives the event bit to signal on @c loop->event.
 * @return ZUZU_OK, or ERR_BUSY if the loop is full.
 */
Err AddLoopBell(Loop *loop, LoopFn fn, void *ctx, uint32_t *bit);

/**
 * @brief Stops calling a source's function and frees its bit.
 *
 * If the watched object lives on, the bit's next user may get extra calls from it.
 *
 * @param[in] loop Loop.
 * @param[in] bit  Bit from AddLoopSource() or AddLoopBell().
 */
void RemoveLoopSource(Loop *loop, uint32_t bit);

/**
 * @brief Calls a function at the end of every pass, once all sources and timers have run.
 *
 * @param[in] loop Loop.
 * @param[in] fn   Function to call, or NULL for none.
 * @param[in] ctx  Its argument.
 */
void SetLoopPassHandler(Loop *loop, LoopFn fn, void *ctx);

/**
 * @brief Arms a timer, or moves it if it is already armed.
 *
 * @param[in] loop  Loop.
 * @param[in] timer Timer; must stay valid until it fires or is cancelled.
 * @param[in] after Milliseconds from now.
 * @param[in] fn    Function to call once; it may arm the timer again.
 * @param[in] ctx   Its argument.
 */
void SetLoopTimer(Loop *loop, LoopTimer *timer, Duration after, LoopFn fn, void *ctx);

/**
 * @brief Disarms a timer. Safe on one that is not armed.
 *
 * @param[in] loop  Loop.
 * @param[in] timer Timer.
 */
void CancelLoopTimer(Loop *loop, LoopTimer *timer);

/**
 * @brief Runs the loop until StopLoop().
 *
 * @param[in] loop Loop.
 * @return The value given to StopLoop(), or an error code if waiting failed.
 */
Err RunLoop(Loop *loop);

/**
 * @brief Runs one pass, for programs with a main loop of their own.
 *
 * @param[in] loop    Loop.
 * @param[in] timeout Longest wait in milliseconds; an armed timer can end it sooner.
 * @return ZUZU_OK, ERR_TIMEOUT if nothing happened, or another error code.
 */
Err StepLoop(Loop *loop, Duration timeout);

/**
 * @brief Makes RunLoop() return after the current pass.
 *
 * @param[in] loop   Loop.
 * @param[in] result What RunLoop() returns.
 */
void StopLoop(Loop *loop, Err result);

#ifdef __cplusplus
}
#endif

#endif /* LOOP_LOOP_H */
