/* SPDX-License-Identifier: BSD-2-Clause */
#include "../../core/src/shared_consumer.h"
#include "boot_info.h"
#ifdef K32_DOS16
#include "dos16.h"
#endif
#ifdef K32_PAGING
#include "vm32.h"
#endif
#ifdef K32_PMM
#include "pmm_boot.h"
#endif
#ifdef K32_PIT
#include "pit.h"
#endif
extern unsigned char __bss_start[],__bss_end[],__heap_start[],__heap_end[];
extern unsigned char __stack_bottom[],__stack_top[];
static struct k32_consumer state;
/* Keep a file-backed canary to audit data loading independently of BSS. */
static volatile uint32_t data_canary=0x32c0ffeeu;
void k32_write_bytes(const char *bytes,size_t length) {
  for (size_t i=0;i<length;++i) __asm__ volatile("outb %0,$0xe9"::"a"((unsigned char)bytes[i]));
}
static const struct k_hal hal={.version=K_HAL_VERSION,.elf_machine=3,
  .name="i386/cooperative-acceptance",.write=k32_write_bytes,
#ifdef K32_PIT
  .ticks=k32_pit_ticks,.timer_start=k32_pit_start,.idle=k32_pit_idle,
#endif
#if K32_XHCI_TEST == 14
  .irq_save=k32_irq_save,.irq_restore=k32_irq_restore,
#endif
#ifdef K32_PAGING
  .vm_base=K32_VM_BASE,.vm_size=K32_VM_SIZE,
  .map_page=k32_hal_map,.unmap_page=k32_hal_unmap,.phys_to_virt=k32_hal_phys,
#endif
};
static void fail(uint32_t code) {
  k_log(&hal,"K32 FAIL code=");k_log_hex(&hal,code);k_log(&hal,"\n");
  for (;;) __asm__ volatile("cli; hlt");
}
#ifdef K32_PIT
static enum k_task_result pit_sleeper(void *context, uint64_t now, uint64_t *wake)
{
  unsigned *runs = context;
  if (++*runs == 3) return K_TASK_DONE;
  *wake = now + 3;
  return K_TASK_SLEEP;
}

static void pit_field(const char *label, uint32_t value)
{
  k_log(&hal, label);
  k_log_hex(&hal, value);
}

static void pit_epoch(unsigned epoch)
{
  struct k_scheduler scheduler = {0};
  unsigned runs = 0, wakes = 0;
  uint32_t id;
  if (hal.timer_start(100) != K_OK || hal.timer_start(100) != K_EBUSY ||
      hal.ticks() != 0 || k32_pic_irq0_in_service() ||
      k_task_add(&scheduler, pit_sleeper, &runs, &id) != K_OK)
    fail(5);
  pit_field("K32 PIT armed epoch=", epoch);
  pit_field(" divisor=", k32_pit_reload(100));
  k_log(&hal, "\n");

  /* This acceptance runs for a handful of ticks. The HAL count remains 64 bit. */
  uint32_t tick = 0, due = 0;
  for (;;) {
    const bool dispatch = tick >= due;
    /* Epoch 1 postpones polling for two deliveries beyond the first wake.
     * Allow up to three additional delivered IRQs at the observation point. */
    const uint32_t defer = epoch && runs == 1 ? 2 : 0;
    if (tick > due + defer + 3) fail(6);
    const unsigned before = runs;
    if (k_tasks_run(&scheduler, tick, K_MAX_TASKS) != dispatch ||
        runs != before + dispatch ||
        (runs < 3 && scheduler.tasks[0].wake_at != (dispatch ? tick + 3 : due))) fail(6);
    pit_field("K32 PIT poll tick=", tick);
    pit_field(" due=", due);
    pit_field(" runs=", runs);
    k_log(&hal, "\n");
    if (runs == 3) break;
    if (dispatch) due = tick + 3;

    do {
      hal.idle();
      uint64_t observed = hal.ticks();
      if (observed <= tick || observed > UINT32_MAX || k32_pic_irq0_in_service()) fail(6);
      tick = (uint32_t)observed;
      ++wakes;
      /* With IF returning clear, each idle must observe a delivered IRQ.
       * Skip scheduler polling during the controlled first delay. */
    } while (epoch && runs == 1 && tick < due + 2);
  }
  k32_pit_stop();
  if (hal.ticks() != tick || k32_pic_irq0_in_service() ||
      k_tasks_run(&scheduler, tick, K_MAX_TASKS) || runs != 3 ||
      k_task_cancel(&scheduler, id) != K_ENOENT)
    fail(7);
  pit_field("K32 PIT stopped epoch=", epoch);
  pit_field(" ticks=", tick);
  pit_field(" wakes=", wakes);
  k_log(&hal, "\n");
}

static void pit_acceptance(void)
{
  if (hal.timer_start(0) != K_EINVAL) fail(5);
  pit_epoch(0);
  pit_epoch(1);
  k_log(&hal, "K32 PIT cooperative scheduler OK\n");
}

#ifdef K32_EVENT_DEADLINE_TEST
struct pit_event_wait {
  struct k_scheduler *scheduler;
  struct k_event event;
  uint32_t id, scenario, deadline;
  int result;
};

static enum k_task_result pit_event_waiter(void *context,uint64_t now,uint64_t *wake)
{
  (void)wake;
  struct pit_event_wait *wait=context;
  wait->result=k_event_wait_until(wait->scheduler,wait->id,&wait->event,wait->deadline);
  pit_field("K32 EVENT wait case=",wait->scenario);
  pit_field(" tick=",(uint32_t)now);
  pit_field(" result=",(uint32_t)wait->result);
  k_log(&hal,"\n");
  if (wait->result==K_EBUSY) return K_TASK_WAIT;
  if (wait->result!=(wait->scenario ? K_ETIMEDOUT : K_OK)) fail(9);
  if (wait->scenario) {
    int result=k_event_wait(wait->scheduler,wait->id,&wait->event);
    pit_field("K32 EVENT repeat tick=",(uint32_t)now);
    pit_field(" result=",(uint32_t)result);
    k_log(&hal,"\n");
    if (result!=K_OK) fail(9);
  }
  return K_TASK_DONE;
}

static void pit_event_deadline(void)
{
  struct k_scheduler scheduler={0};
  struct pit_event_wait signal={.scheduler=&scheduler,.deadline=12};
  struct pit_event_wait timeout={.scheduler=&scheduler,.scenario=1,.deadline=8};
  if (hal.timer_start(100)!=K_OK || hal.ticks()!=0 || k32_pic_irq0_in_service() ||
      k_task_add(&scheduler,pit_event_waiter,&signal,&signal.id)!=K_OK ||
      k_task_add(&scheduler,pit_event_waiter,&timeout,&timeout.id)!=K_OK) fail(9);
  pit_field("K32 EVENT armed signal=",signal.deadline);
  pit_field(" timeout=",timeout.deadline);
  pit_field(" divisor=",k32_pit_reload(100));
  k_log(&hal,"\n");
  if (k_tasks_run(&scheduler,0,K_MAX_TASKS)!=2 || signal.result!=K_EBUSY || timeout.result!=K_EBUSY)
    fail(9);

  uint32_t tick=0,wakes=0;
  while (timeout.result==K_EBUSY) {
    const bool first=tick==0;
    hal.idle();
    uint64_t observed=hal.ticks();
    if (observed<=tick || observed>UINT32_MAX || k32_pic_irq0_in_service()) fail(9);
    tick=(uint32_t)observed;
    ++wakes;
    if (first) {
      if (tick>=timeout.deadline || tick>=signal.deadline || k_event_signal(&scheduler,&signal.event)!=K_OK) fail(9);
      pit_field("K32 EVENT signal tick=",tick);
      k_log(&hal,"\n");
    }
    const bool due=tick>=timeout.deadline;
    if (due) {
      if (k_tasks_run(&scheduler,tick,0)!=0) fail(9);
      pit_field("K32 EVENT expired tick=",tick);
      k_log(&hal,"\n");
      if (k_event_signal(&scheduler,&timeout.event)!=K_OK || !timeout.event.pending) fail(9);
      pit_field("K32 EVENT late tick=",tick);
      k_log(&hal,"\n");
    }
    if (k_tasks_run(&scheduler,tick,K_MAX_TASKS)!=(unsigned)first+(unsigned)due) fail(9);
  }
  k32_pit_stop();
  if (hal.ticks()!=tick || k32_pic_irq0_in_service() || signal.result!=K_OK || timeout.result!=K_ETIMEDOUT ||
      signal.event.pending || timeout.event.pending || k_task_cancel(&scheduler,signal.id)!=K_ENOENT ||
      k_task_cancel(&scheduler,timeout.id)!=K_ENOENT) fail(9);
  pit_field("K32 EVENT stopped ticks=",tick);
  pit_field(" wakes=",wakes);
  k_log(&hal,"\nK32 EVENT deadlines OK\n");
}
#endif
#endif

void kernel32_main(void) {
  uintptr_t esp;__asm__ volatile("movl %%esp,%0":"=r"(esp));
  if (data_canary!=0x32c0ffeeu || esp<(uintptr_t)__stack_bottom || esp>=(uintptr_t)__stack_top) fail(1);
  /* Scan every BSS/arena byte before publishing state or touching the arena. */
  for (unsigned char *p=__bss_start;p<__bss_end;++p) if (*p) fail(2);
  k_log(&hal,"K32 ENTRY protected-mode BSS/data/stack OK\n");
#ifdef K32_BOUNDARY
  extern const volatile uint32_t k32_boundary_sector[];
  extern unsigned char __kernel_load_end[];
  const uintptr_t load_end=(uintptr_t)__kernel_load_end;
  if ((uintptr_t)k32_boundary_sector != load_end-512 || (uintptr_t)__bss_start < load_end ||
      (uintptr_t)__bss_end <= load_end || (uintptr_t)__bss_end > (uintptr_t)__stack_bottom)
    fail(8);
  for (uint32_t i = 0; i < 128; ++i)
    if (k32_boundary_sector[i] != (0x6139c000u + i)) fail(8);
  k_log(&hal, "K32 boundary last sector and extended BSS OK\n");
#endif
  if ((uintptr_t)__heap_start%16 || __heap_end-__heap_start!=4096) fail(3);
#ifdef K32_DOS16
  k32_dos16_probe_bios_devices();
#endif
#ifdef K32_PMM
  int status = k32_pmm_acceptance(&state, &hal);
  if (status) fail((uint32_t)-status);
#else
  if (k32_consumer_run(&state,__heap_start,4096,&hal,5)!=K_OK) fail(state.failure);
#endif
#ifdef K32_PIT
  pit_acceptance();
#ifdef K32_EVENT_DEADLINE_TEST
  pit_event_deadline();
#endif
#endif
  for (;;) __asm__ volatile("cli; hlt");
}

#ifdef K32_E820
void kernel32_boot_validate(void) {
 extern unsigned char __bios_admission_end[];
 struct k_boot_info info;
 if(k32_bios_decode((const void *)0x5000,K32_BIOS_BYTES,&info) ||
    k32_bios_layout(&info,0x5000,(uintptr_t)__bios_admission_end)) fail(4);
 k_log(&hal,"K32 BIOS E820 layout accepted\n");
 for(uint32_t i=0;i<info.range_count;++i) {
  k_log(&hal,"E820 base=");k_log_hex(&hal,info.ranges[i].base);
  k_log(&hal," length=");k_log_hex(&hal,info.ranges[i].length);k_log(&hal,"\n");
 }
 k_log(&hal,"K32 IDT active\n");
}

#endif
