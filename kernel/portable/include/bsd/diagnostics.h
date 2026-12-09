/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_DIAGNOSTICS_H
#define BSD_DIAGNOSTICS_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#define K_DIAG_CAPACITY 32u
#define K_DIAG_LOADER 1u
#define K_DIAG_ERROR 2u
#define K_DIAG_COMMAND 1u
/* DIAG-001..004: same CPU, cooperative calls ONLY, never IRQ/NMI/other CPU.
 * Zero-initialize once before publication. Caller owns queue storage until all
 * producers are detached and no drain is running. Never copy/reset a live queue.
 * Records contain values, not pointers/borrowed strings; context is a numeric ID.
 * start/stop are idempotent and preserve pending events and loss accounting.
 * Stop consumption, detach producers, then drain after restart or discard the
 * whole quiescent object before freeing its storage. Push is allowed stopped.
 * Do not alias API outputs/context with queue storage or mutate published fields.
 * No operation on the same queue is allowed inside a sink (returns K_EBUSY).
 * A sink must return in bounded time, must not yield, retain the record pointer,
 * or produce diagnostics through another queue. HAL output is not instrumented.
 * A failed sink consumes its attempted event, stops the consumer and leaves the
 * rest pending. Explicit start resumes; no implicit retry or recursive logging.
 * dropped counts capacity refusals only, saturating with a separate overflow
 * flag; invalid/reentrant calls return errors but are not capacity losses. */
struct k_diag_event { uint32_t source; int32_t code; uint32_t level, context; };
struct k_diag_queue {
  struct k_diag_event events[K_DIAG_CAPACITY];
  uint32_t head, count, dropped;
  bool dropped_saturated, running, dispatching;
};
typedef int (*k_diag_sink)(void *context, const struct k_diag_event *event);
int k_diag_start(struct k_diag_queue *queue);
int k_diag_stop(struct k_diag_queue *queue);
int k_diag_push(struct k_diag_queue *queue, const struct k_diag_event *event);
int k_diag_take(struct k_diag_queue *queue, struct k_diag_event *event);
/* processed includes a failed sink attempt; <= min(budget, initial count).
 * Reports the exact sink error. No callback/context pointers are stored. */
int k_diag_drain(struct k_diag_queue *queue, size_t budget, k_diag_sink sink,
                 void *context, size_t *processed);
#endif
