/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/kernel.h>
#include <bsd/diagnostics.h>
_Static_assert(sizeof(struct k_diag_event)==16, "diagnostic value record layout");
int k_diag_start(struct k_diag_queue *q) {
  if (!q) return K_EINVAL;
  if (q->dispatching) return K_EBUSY;
  q->running=true;return K_OK;
}
int k_diag_stop(struct k_diag_queue *q) {
  if (!q) return K_EINVAL;
  if (q->dispatching) return K_EBUSY;
  q->running=false;return K_OK;
}
int k_diag_push(struct k_diag_queue *q,const struct k_diag_event *event) {
  if (!q || !event) return K_EINVAL;
  if (q->dispatching) return K_EBUSY;
  if (q->count==K_DIAG_CAPACITY) {
    if (q->dropped==UINT32_MAX) q->dropped_saturated=true;
    else ++q->dropped;
    return K_ENOMEM;
  }
  q->events[(q->head+q->count)%K_DIAG_CAPACITY]=*event;++q->count;return K_OK;
}
static void take(struct k_diag_queue *q,struct k_diag_event *event) {
  *event=q->events[q->head];q->head=(q->head+1)%K_DIAG_CAPACITY;--q->count;
}
int k_diag_take(struct k_diag_queue *q,struct k_diag_event *event) {
  if (!q || !event) return K_EINVAL;
  if (q->dispatching || !q->running) return K_EBUSY;
  if (!q->count) return K_ENOENT;
  take(q,event);return K_OK;
}
int k_diag_drain(struct k_diag_queue *q,size_t budget,k_diag_sink sink,void *context,size_t *processed) {
  if (!q || !sink || !processed) return K_EINVAL;
  /* Reject before touching caller outputs: they can alias an outer drain's
   * processed value when a misbehaving sink attempts recursive entry. */
  if (q->dispatching) return K_EBUSY;
  *processed=0;
  if (!q->running) return K_EBUSY;
  size_t limit=q->count;if (limit>budget) limit=budget;
  q->dispatching=true;int error=K_OK;
  while (*processed<limit) {
    struct k_diag_event event;take(q,&event);++*processed;
    error=sink(context,&event);
    if (error) {q->running=false;break;}
  }
  q->dispatching=false;return error;
}
