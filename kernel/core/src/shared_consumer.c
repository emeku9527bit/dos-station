/* SPDX-License-Identifier: BSD-2-Clause */
#include "shared_consumer.h"
#include <string.h>
#define CHECK(x) do { if (!(x)) { s->failure=__LINE__; return K_TASK_DONE; } } while (0)
#define REQUIRE(x) do { if (!(x)) { s->failure=__LINE__; return K_EFAULT; } } while (0)
/* Consumer-local source/context IDs, not frozen syscall or wire numbers. */
#define HEAP_SOURCE 2u
#define ARENA_CONTEXT 32u
struct cancel_context { struct k32_consumer *owner; uint32_t magic; };
static void stage(struct k32_consumer *s,const char *message) { k_log(s->hal,message); }
static enum k_task_result waiter(void *context,uint64_t now,uint64_t *wake) {
  struct k32_consumer *s=context;(void)now;(void)wake;
  int e=k_event_wait(&s->scheduler,s->waiter_id,&s->ready);
  if (e==K_EBUSY) { stage(s,"K32 WAIT registered\n");return K_TASK_WAIT; }
  CHECK(e==K_OK && s->cleaned && s->seen==2);
  CHECK(s->failed_allocation==NULL && s->allocation_error==K_ENOMEM);
  void *p=k_alloc(&s->heap,4000);CHECK(p && (uintptr_t)p%16==0);
  memset(p,0x3c,4000);CHECK(k_free(&s->heap,p)==K_OK);
  ++s->continued;stage(s,"K32 CONTINUE other-task allocation/free\n");return K_TASK_DONE;
}
static enum k_task_result cancelled_task(void *context,uint64_t now,uint64_t *wake) {
  struct cancel_context *c=context;struct k32_consumer *s=c->owner;(void)now;(void)wake;
  CHECK(c->magic==0xcace0032u);++s->cancel_calls;
  CHECK(k_task_cancel(&s->scheduler,s->cancel_id)==K_EBUSY);
  CHECK(k_tasks_run(&s->scheduler,UINT64_MAX,16)==0);
  CHECK(k_event_wait(&s->scheduler,s->cancel_id,&s->cancelled)==K_EBUSY);
  stage(s,"K32 CANCEL waiting-context live\n");return K_TASK_WAIT;
}
static enum k_task_result producer(void *context,uint64_t now,uint64_t *wake) {
  struct k32_consumer *s=context;
  if (!s->producer_phase) {
    CHECK(now==0);
    /* Actual allocator exhaustion, bounded by arena and fixed bookkeeping.
     * k_alloc returns NULL (no integer error); retain it and map NULL to ENOMEM. */
    for (size_t i=0;i<32;++i) {
      void *p=k_alloc(&s->heap,128);
      if (!p) { s->failed_allocation=p;s->allocation_error=K_ENOMEM;break; }
      s->blocks[s->allocated++]=p;memset(p,(int)(0xa5u^i),128);
    }
    CHECK(s->allocated>1 && s->allocated<32 && s->allocation_error==K_ENOMEM);
    struct k_diag_event event={HEAP_SOURCE,s->allocation_error,K_DIAG_ERROR,ARENA_CONTEXT};
    CHECK(k_diag_push(&s->diagnostics,&event)==K_OK);
    CHECK(k_alloc(&s->heap,128)==NULL); /* second real capacity refusal */
    ++event.context;CHECK(k_diag_push(&s->diagnostics,&event)==K_OK);
    event.code=0; /* publication copies the whole value */
    stage(s,"K32 EXHAUST null=1 error=-12 events=2\n");
    s->producer_phase=1;*wake=s->delay;return K_TASK_SLEEP;
  }
  CHECK(now==s->delay && s->seen==2 && s->diagnostics.count==0);
  CHECK(s->failed_allocation==NULL && s->allocation_error==K_ENOMEM);
  for (size_t i=0;i<s->allocated;++i) {
    const unsigned char *p=s->blocks[i];
    for (size_t j=0;j<128;++j) CHECK(p[j]==(unsigned char)(0xa5u^i));
    CHECK(k_free(&s->heap,s->blocks[i])==K_OK);
  }
  void *p=k_alloc(&s->heap,128);CHECK(p==s->blocks[0]);
  CHECK(k_free(&s->heap,p)==K_OK);s->cleaned=true;
  stage(s,"K32 RECOVER cleanup/coalesce allocation/free\n");
  CHECK(k_event_signal(&s->scheduler,&s->ready)==K_OK);
  stage(s,"K32 SIGNAL ready\n");return K_TASK_DONE;
}
static int sink(void *context,const struct k_diag_event *event) {
  struct k32_consumer *s=context;
  if (event->source!=HEAP_SOURCE || event->code!=K_ENOMEM || event->level!=K_DIAG_ERROR ||
      event->context!=ARENA_CONTEXT+s->seen) return K_EINVAL;
  size_t processed=99;struct k_diag_event ignored;
  if (k_diag_push(&s->diagnostics,event)!=K_EBUSY ||
      k_diag_take(&s->diagnostics,&ignored)!=K_EBUSY ||
      k_diag_stop(&s->diagnostics)!=K_EBUSY || k_diag_start(&s->diagnostics)!=K_EBUSY ||
      k_diag_drain(&s->diagnostics,1,sink,s,&processed)!=K_EBUSY || processed!=99) return K_EFAULT;
  k_log(s->hal,"K32 DIAG source=");k_log_hex(s->hal,event->source);
  k_log(s->hal," code=");k_log_hex(s->hal,(uint64_t)(int64_t)event->code);
  k_log(s->hal," level=");k_log_hex(s->hal,event->level);
  k_log(s->hal," context=");k_log_hex(s->hal,event->context);k_log(s->hal,"\n");
  ++s->seen;return K_OK;
}
int k32_consumer_run(struct k32_consumer *s,void *arena,size_t bytes,const struct k_hal *hal,uint64_t delay) {
  if (!s || !hal || !hal->write || bytes!=4096 || !delay || delay==UINT64_MAX) return K_EINVAL;
  s->hal=hal;s->delay=delay;
  REQUIRE(k_heap_init(&s->heap,arena,bytes)==K_OK);
  REQUIRE(k_diag_start(&s->diagnostics)==K_OK);
  stage(s,"K32 INIT shared heap/scheduler/events/diagnostics\n");
  struct cancel_context *c=k_alloc(&s->heap,128);REQUIRE(c);
  c->owner=s;c->magic=0xcace0032u;
  REQUIRE(k_task_add(&s->scheduler,waiter,s,&s->waiter_id)==K_OK);
  REQUIRE(k_task_add(&s->scheduler,cancelled_task,c,&s->cancel_id)==K_OK);
  REQUIRE(k_task_add(&s->scheduler,producer,s,&s->producer_id)==K_OK);
  REQUIRE(k_tasks_run(&s->scheduler,0,1)==1 && !s->failure);
  REQUIRE(k_tasks_run(&s->scheduler,0,1)==1 && !s->failure && s->cancel_calls==1);
  REQUIRE(k_task_cancel(&s->scheduler,s->cancel_id)==K_OK);
  /* Cancellation synchronously detaches wait/delivery; callback has returned.
   * Only now free the heap context. Subsequent producer allocations overwrite it. */
  for (size_t i=0;i<K_MAX_TASKS;++i) {
    const struct k_task *t=&s->scheduler.tasks[i];
    REQUIRE(t->id!=s->cancel_id && t->context!=c &&
            t->waiting!=&s->cancelled && t->delivered!=&s->cancelled);
  }
  REQUIRE(k_free(&s->heap,c)==K_OK);c=NULL;
  stage(s,"K32 CANCEL detached/context freed\n");
  REQUIRE(k_event_signal(&s->scheduler,&s->cancelled)==K_OK);
  REQUIRE(k_tasks_run(&s->scheduler,0,1)==1 && !s->failure);
  size_t processed=99;
  REQUIRE(s->diagnostics.count==2);
  REQUIRE(k_diag_drain(&s->diagnostics,0,sink,s,&processed)==K_OK && !processed && s->diagnostics.count==2);
  stage(s,"K32 BUDGET zero pending=2\n");
  REQUIRE(k_diag_drain(&s->diagnostics,1,sink,s,&processed)==K_OK && processed==1 && s->diagnostics.count==1);
  stage(s,"K32 BUDGET one pending=1 reentry=blocked\n");
  REQUIRE(k_diag_stop(&s->diagnostics)==K_OK);
  REQUIRE(k_diag_drain(&s->diagnostics,1,sink,s,&processed)==K_EBUSY && !processed && s->diagnostics.count==1);
  REQUIRE(k_diag_start(&s->diagnostics)==K_OK);
  REQUIRE(k_diag_drain(&s->diagnostics,1,sink,s,&processed)==K_OK && processed==1 && !s->diagnostics.count);
  stage(s,"K32 RESTART pending=0 reentry=blocked\n");
  REQUIRE(k_tasks_run(&s->scheduler,delay-1,16)==0);
  stage(s,"K32 CLOCK deterministic sleep preserved\n");
  REQUIRE(k_tasks_run(&s->scheduler,delay,16)==1 && !s->failure && s->cleaned);
  REQUIRE(k_tasks_run(&s->scheduler,delay,16)==1 && !s->failure && s->continued==1);
  REQUIRE(k_tasks_run(&s->scheduler,delay+1,16)==0 && s->cancel_calls==1);
  REQUIRE(k_task_cancel(&s->scheduler,s->cancel_id)==K_ENOENT);
  REQUIRE(!s->diagnostics.dropped && !s->diagnostics.dropped_saturated);
  REQUIRE(k_diag_stop(&s->diagnostics)==K_OK);
  /* All tasks are detached before the caller can release state/event/arena. */
  for (size_t i=0;i<K_MAX_TASKS;++i) REQUIRE(!s->scheduler.tasks[i].used);
  stage(s,"K32 PASS tasks=0 events=2 dropped=0 original=-12\n");return K_OK;
}
