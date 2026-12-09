/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELF_DOS_SHARED_CONSUMER_H
#define ELF_DOS_SHARED_CONSUMER_H
#include <bsd/kernel.h>
#include <bsd/diagnostics.h>
/* Internal acceptance consumer, not a syscall ABI. All storage outlives callbacks.
 * One cooperative CPU, never IRQ/NMI/SMP. Caller supplies a 16-aligned 4096-byte
 * arena and a zero-initialized, unpublished state for each independent run. */
struct k32_consumer {
  struct k_heap heap;
  struct k_scheduler scheduler;
  struct k_event ready, cancelled;
  struct k_diag_queue diagnostics;
  const struct k_hal *hal;
  void *blocks[32], *failed_allocation;
  size_t allocated, seen;
  uint32_t waiter_id, producer_id, cancel_id;
  uint32_t failure, cancel_calls, continued, producer_phase;
  int allocation_error;
  bool cleaned;
  uint64_t delay;
};
int k32_consumer_run(struct k32_consumer *, void *, size_t, const struct k_hal *, uint64_t);
#endif
