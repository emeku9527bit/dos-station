/* SPDX-License-Identifier: BSD-2-Clause */
#include "vm32.h"
#include "pit.h"
#include "fpu.h"
#ifdef K32_VM86
#include "dos16.h"
#endif
#include <string.h>
#ifdef K32_ELF32
#include "native32.h"
#include <bsd/native32_startup.h>
#ifdef K32_DISK
#include "launch.h"
#endif
#endif

#define CANARY 0x63c1204du
#define DEFAULT_BUDGET 64u

static _Alignas(16) uint64_t user_gdt[6];
static _Alignas(16) struct k32_tss user_tss;
static _Alignas(4096) unsigned char user_entry_stack[8192];
static volatile uint32_t kernel_canary = CANARY;

uint32_t k32_saved_kernel_sp;
extern unsigned char __bss_start[], __resident_end[], k32_exception_busy;
extern unsigned char __stack_bottom[], __stack_top[];
extern unsigned char k32_app_start[], k32_app_end[], k32_app_spin[], k32_app_spin_end[];
extern unsigned char k32_app_read[], k32_fault_read[], k32_app_write[], k32_fault_write[];
extern unsigned char k32_fault_ro[], k32_app_alias[], k32_fault_alias[], k32_fault_guard[];
extern unsigned char k32_fault_cli[], k32_app_out[], k32_fault_out[], k32_fault_gate[];
extern unsigned char k32_app_div[], k32_fault_div[];
extern void k32_load_user_gdt(const void *gdtr);
extern void k32_enter_user(uint32_t entry, uint32_t stack);
#ifdef K32_PROCESSES
extern void k32_resume_user(const struct k32_user_frame *frame);
#endif

struct run_state {
    struct k32_user_frame final, irq_sample;
    struct k32_user_run run;
#ifdef K32_ELF32
    struct k32_native native;
#endif
    uint32_t cr2, pings, spin_irqs, spin_start, spin_end, kernel_sp;
};
static struct run_state current;

static uint32_t app_address(const unsigned char *label)
{
    return K32_USER_CODE + ((uintptr_t)label - (uintptr_t)k32_app_start);
}

static uint32_t stack_top(void)
{
    return (uintptr_t)user_entry_stack + sizeof(user_entry_stack);
}

int k32_user_trap(struct k32_frame *frame, uint32_t cr2, bool irq)
{
    if (current.run.reason != K32_USER_RUNNING || !k32_is_user_frame(frame) ||
        (uintptr_t)frame != stack_top() - sizeof(struct k32_user_frame))
        return 0;
    struct k32_user_frame *user = (void *)frame;
    if ((user->ss & 0xffff) != K32_USER_DS) return 0;
#ifdef K32_SHELL
    /* A validated hardware IRQ4 is transparent to the interrupted program. */
    if (irq && frame->vector == K32_IRQ4_VECTOR) return 1;
#endif
    if (irq && frame->vector == K32_IRQ0_VECTOR &&
        frame->eip >= current.spin_start && frame->eip < current.spin_end) {
        ++current.spin_irqs;
        current.irq_sample = *user;
    }
    if (!irq && frame->vector == K32_USER_GATE && frame->eax == K32_USER_PING &&
        current.pings != UINT32_MAX) ++current.pings;

    int action;
#ifdef K32_ELF32
    if (!irq && frame->vector == BSD32_GATE)
        action = k32_native_call(&current.native, &current.run, frame);
    else
#endif
        action = k32_user_event(&current.run, frame, irq, current.spin_irqs);
    if (action == 2) {
        current.final = *user;
        current.cr2 = frame->vector == 14 ? cr2 : 0;
    } else if (action == 1) {
        k32_user_return_flags(frame, irq);
    }
    return action;
}

struct gdtr { uint16_t limit; uint32_t base; } __attribute__((packed));
_Static_assert(sizeof(struct gdtr) == 6, "legacy GDTR");

static uint32_t flags(void)
{
    uint32_t value;
    __asm__ volatile("pushfl; popl %0" : "=r"(value) :: "memory");
    return value;
}

#ifdef K32_DISK
bool k32_user_install_gdt(void)
#else
static bool k32_user_install_gdt(void)
#endif
{
    if ((flags() & 0x200) || (uintptr_t)user_entry_stack < (uintptr_t)__bss_start ||
        stack_top() > (uintptr_t)__resident_end || stack_top() % 16 ||
        stack_top() > (uintptr_t)__stack_bottom)
        return false;
    user_gdt[1] = UINT64_C(0x00cf9a000000ffff);
    user_gdt[2] = UINT64_C(0x00cf92000000ffff);
    user_gdt[3] = UINT64_C(0x00cffa000000ffff);
    user_gdt[4] = UINT64_C(0x00cff2000000ffff);
    user_tss.esp0 = stack_top();
    user_tss.ss0 = 16;
    user_tss.iomap = sizeof(user_tss);
    user_gdt[5] = k32_tss_descriptor((uintptr_t)&user_tss);

    struct gdtr expected = {sizeof(user_gdt) - 1, (uintptr_t)user_gdt};
    k32_load_user_gdt(&expected);
    struct gdtr actual;
    uint16_t tr, cs, ss;
    __asm__ volatile("sgdt %0; str %1; movw %%cs,%2; movw %%ss,%3"
                     : "=m"(actual), "=r"(tr), "=r"(cs), "=r"(ss));
    return actual.limit == expected.limit && actual.base == expected.base &&
           tr == K32_USER_TR && cs == 8 && ss == 16 &&
           ((volatile uint64_t *)user_gdt)[5] ==
                (k32_tss_descriptor((uintptr_t)&user_tss) | (UINT64_C(2) << 40));
}

static void field(const struct k_hal *hal, const char *label, uint32_t value)
{
    k_log(hal, label);
    k_log_hex(hal, value);
}

static void frame_log(const struct k_hal *hal, const struct k32_user_frame *user)
{
    field(hal, " vector=", user->core.vector);
    field(hal, " error=", user->core.error);
    field(hal, " eip=", user->core.eip);
    field(hal, " cs=", user->core.cs & 0xffff);
    field(hal, " ss=", user->ss & 0xffff);
    field(hal, " esp=", user->esp);
    field(hal, " eflags=", user->core.eflags);
    /* PUSHAD saved ESP after vector/error normalization. */
    field(hal, " frame=", user->core.stub_esp - K32_VECTOR);
}

static int run_application(uint32_t entry, uint32_t stack, uint32_t spin_start, uint32_t spin_end,
                           uint32_t budget)
{
    if (k32_saved_kernel_sp || (flags() & 0x600)) return K_EBUSY;
    int error = k32_user_begin(&current.run, budget);
    if (error) return error;
    current.spin_start = spin_start;
    current.spin_end = spin_end;
    struct k32_fp_context fp;
    k32_fp_enter(&fp, flags());
    k32_enter_user(entry, stack);
#ifdef K32_PROCESSES
    while (current.native.process &&
           (current.native.process->wait_reply || current.native.process->console_wait_reply)) {
        int result;
        if (current.native.process->wait_reply) {
            struct run_state suspended = current;
            memset(&current, 0, sizeof(current));
            k32_child_run(suspended.native.process->child);
            current = suspended;
            result = k32_native_complete_wait(&current.native);
        } else {
            result = k32_native_complete_console_wait(&current.native);
        }
        current.final.core.eax = (uint32_t)result;
        k32_user_return_flags(&current.final.core, false);
        k32_resume_user(&current.final);
    }
#endif
    k32_fp_leave(&fp);
    uintptr_t sp;
    __asm__ volatile("mov %%esp,%0" : "=r"(sp));
    if (current.run.reason <= K32_USER_RUNNING || k32_saved_kernel_sp || k32_exception_busy ||
        (flags() & 0x600) || k32_pic_irq0_in_service() ||
        sp < (uintptr_t)__stack_bottom || sp >= (uintptr_t)__stack_top)
        return K_EINVAL;
    current.kernel_sp = sp;
    return current.run.reason == K32_USER_EXITED ? K_OK : (int32_t)current.run.status;
}

#ifdef K32_DISK
bool k32_user_active(void)
{
    return current.run.reason != K32_USER_IDLE || k32_saved_kernel_sp;
}
#ifdef K32_DOS16
int k32_run_com(struct k_pmm *pmm, const struct k_hal *hal, const struct k32_com_request *request,
                struct k32_launch_result *result)
{
    if (k32_user_active()) return K_EBUSY;
    uint16_t tr;
    __asm__ volatile("str %0" : "=r"(tr));
    if (tr != K32_USER_TR || user_tss.esp0 != stack_top()) return K_EINVAL;
    int error = k32_dos16_run(pmm, hal, stack_top(), request, result);
    if (k32_saved_kernel_sp || k32_exception_busy || kernel_canary != CANARY ||
        user_tss.esp0 != stack_top() || (flags() & 0x600)) __builtin_trap();
    return error;
}
#endif
int k32_run_loaded(const struct k32_native *native,uint32_t stack,uint32_t budget,
                   struct k32_launch_result *result)
{
    if (k32_user_active()) return K_EBUSY;
    uint16_t tr;
    __asm__ volatile("str %0" : "=r"(tr));
    if (!k32_pit_armed() || tr != K32_USER_TR || user_tss.esp0 != stack_top())
        return K_EINVAL;
    current.native = *native;
    int error = run_application((uint32_t)native->image->entry,stack,0,0,budget);
    if (current.run.reason != K32_USER_IDLE) {
        const struct k32_frame *f = &current.final.core;
        if (!current.kernel_sp || kernel_canary != CANARY || user_tss.esp0 != stack_top() ||
            (f->cs & 0xffff) != K32_USER_CS || (current.final.ss & 0xffff) != K32_USER_DS)
            __builtin_trap();
        *result = (struct k32_launch_result){
            .reason = current.run.reason, .status = current.run.status,
            .vector = f->vector, .error = f->error, .eip = f->eip, .cr2 = current.cr2,
            .cs = f->cs & 0xffff, .delivered = current.run.delivered,
        };
        error = K_OK;
    }
    memset(&current,0,sizeof(current));
    return error;
}
#endif

struct test_case {
    const unsigned char *entry, *fault;
    uint16_t vector, error;
    uint32_t address;
};

static int verify_run(struct k_pmm *pmm, const struct k_hal *hal, size_t size,
                      unsigned id, const struct test_case *test)
{
    uint32_t before = pmm->available;
    struct k32_user_pages pages = {0};
    int error = k32_hal_user_start(&pages, k32_app_start, size, (uintptr_t)&kernel_canary);
    if (error) return error;
    int run = run_application(app_address(test->entry), K32_USER_TOP,
                              app_address(k32_app_spin), app_address(k32_app_spin_end), DEFAULT_BUDGET);
    uint32_t code_pa = (uint32_t)pages.first;
    uint32_t expected_cr2 = test->address == 1 ? (uintptr_t)&kernel_canary :
                            test->address == 2 ? code_pa : test->address;
    const struct k32_frame *f = &current.final.core;
    bool ok = f->vector == test->vector && f->error == test->error &&
        current.cr2 == expected_cr2 && kernel_canary == CANARY &&
        ((f->eflags & 0x3202) == K32_USER_ENTRY_FLAGS);
    if (test->fault) {
        ok = ok && run == K_EFAULT && current.run.reason == K32_USER_FAULTED && f->eip == app_address(test->fault) && current.run.status == (uint32_t)K_EFAULT;
    } else {
        const struct k32_user_frame *irq = &current.irq_sample;
        const uint32_t *data = hal->phys_to_virt(code_pa + K_PAGE_SIZE);
        ok = ok && run == K_OK && current.run.reason == K32_USER_EXITED && current.pings >= 2 && current.spin_irqs && current.run.status == K32_USER_RESULT &&
            current.final.esp == K32_USER_TOP && data && data[2] == 0xfacecafeu &&
            irq->core.ebx == K32_USER_ARG && irq->core.esi == 0x1666 &&
            irq->core.edi == 0x2777 && irq->core.ebp == 0x3888 &&
            irq->esp == K32_USER_TOP - 4 && irq->core.stub_esp - K32_VECTOR == stack_top() - 76;
    }
    field(hal, "K32 USER result case=", id);
    field(hal, " status=", current.run.status);
    field(hal, " code_pa=", code_pa);
    field(hal, " cr2=", current.cr2);
    field(hal, " pings=", current.pings);
    field(hal, " irqs=", current.run.delivered);
    frame_log(hal, &current.final);
    k_log(hal, "\n");
    if (!test->fault && current.spin_irqs) {
        k_log(hal, "K32 USER IRQ");
        frame_log(hal, &current.irq_sample);
        k_log(hal, "\n");
    }
    error = k32_hal_user_finish(&pages);
    memset(&current, 0, sizeof(current));
    if (error || pmm->available != before || !ok) return K_EFAULT;
    field(hal, "K32 USER cleanup available=", pmm->available);
    k_log(hal, "\n");
    return K_OK;
}

#if defined(K32_ELF32) && !defined(K32_DISK)
#include "app-metadata.h"
#include "native32-metadata.h"
#include "native32-argv-metadata.h"
extern const unsigned char k32_elf_blob[], k32_elf_blob_end[];
extern const unsigned char k32_native_blob[], k32_native_blob_end[];
extern const unsigned char k32_argv_blob[], k32_argv_blob_end[];
static struct k_image elf_image;
static const struct k_hal *argv_hal;
static unsigned char argv_expected[BSD32_ARG_BYTES_MAX + 2 * BSD32_ARG_MAX + 1];
static size_t argv_expected_size, argv_written;
static bool argv_output_matches;

static void argv_console(const char *bytes, size_t size)
{
    if (size > argv_expected_size - argv_written ||
        memcmp(argv_expected + argv_written, bytes, size)) argv_output_matches = false;
    if (size <= argv_expected_size - argv_written) argv_written += size;
    argv_hal->write(bytes, size);
}

static void argv_expect(const struct k32_arg *args, size_t argc)
{
    argv_expected_size = argv_written = 0;
    argv_output_matches = true;
    for (size_t i = 0; i < argc; ++i) {
        argv_expected[argv_expected_size++] = '[';
        if (args[i].length) {
            memcpy(argv_expected + argv_expected_size, args[i].bytes, args[i].length);
            argv_expected_size += args[i].length;
        }
        argv_expected[argv_expected_size++] = ']';
    }
    argv_expected[argv_expected_size++] = '\n';
}

/* Fail during stack mapping, after several image and stack PTEs exist. */
static int fail_stack_map(uint64_t va, uint64_t pa, uint32_t flags)
{
    return va == K32_USER_TOP - 2 * K_PAGE_SIZE ? K_EBUSY : k32_hal_elf_map(va, pa, flags);
}

static struct k_hal elf_loader(const struct k_hal *hal, bool fail_map)
{
    return (struct k_hal){
        .elf_machine = hal->elf_machine, .vm_base = K32_ELF_BASE,
        .vm_size = K32_USER_TOP - K32_ELF_BASE, .phys_to_virt = hal->phys_to_virt,
        .map_page = fail_map ? fail_stack_map : k32_hal_elf_map, .unmap_page = k32_hal_elf_unmap,
#ifdef K32_PAE
        .code_alias_write = k32_hal_code_alias_write,
#endif
    };
}

static int finish_elf(struct k_pmm *pmm, const struct k_hal *loader,
                      struct k_services *services, uint32_t baseline, const struct k_hal *hal)
{
    current.native = (struct k32_native){0};
    int error = k_image_unload(&elf_image, pmm, loader);
    memset(services, 0, sizeof(*services));
    memset(&current, 0, sizeof(current));
    if (error) {
        field(hal, "K32 ELF cleanup_error=", error);
        k_log(hal, "\n");
        return error;
    }
    return elf_image.page_count || elf_image.entry || elf_image.stack ||
           pmm->available != baseline ? K_EFAULT : K_OK;
}

static int verify_elf(struct k_pmm *pmm, const struct k_hal *hal, const unsigned char *bytes,
                      uint32_t expected_entry, uint32_t budget, int expected_error, bool native)
{
    struct k_hal loader = elf_loader(hal, expected_error == K_EBUSY);
    struct k_services services = {0};
    uint32_t baseline = pmm->available;
    int error = k_image_load(&elf_image, pmm, &loader, bytes,
                             native ? K32_NATIVE_BYTES : K32_APP_BYTES, &services);
    if (elf_image.cleanup_error) {
        field(hal, "K32 ELF load error=", error);
        field(hal, " cleanup_error=", elf_image.cleanup_error);
        k_log(hal, "\n");
        return error;
    }
    if (error) {
        if (error != expected_error || services.span_count || elf_image.page_count ||
            elf_image.entry || elf_image.stack || pmm->available != baseline ||
            current.run.reason != K32_USER_IDLE || k32_saved_kernel_sp)
            return K_EFAULT;
        field(hal, "K32 ELF rejected error=", error);
        field(hal, " available=", baseline);
        k_log(hal, "\n");
        return K_OK;
    }
    bool launch = !expected_error && elf_image.entry == expected_entry &&
                  elf_image.stack == K32_USER_TOP && elf_image.page_count == (native ? K32_NATIVE_PAGES : K32_APP_PAGES) &&
                  services.span_count == 3;
    if (launch)
        current.native = (struct k32_native){k32_hal_elf_vm(), &elf_image, hal->write};
    int run = launch ? run_application((uint32_t)elf_image.entry, (uint32_t)elf_image.stack,
                                        native ? 0 : K32_APP_ELF32_SPIN,
                                        native ? 0 : K32_APP_ELF32_SPIN_END, budget) : K_EINVAL;
    bool readonly = expected_entry == K32_APP_ELF32_FAULT_RO;
    bool fault = readonly || expected_entry == K32_APP_ELF32_FAULT;
    bool noisy = expected_entry == K32_APP_ELF32_PING_TIMEOUT;
    bool timeout = native ? expected_entry == K32_NATIVE_LOOP :
                            noisy || expected_entry == K32_APP_ELF32_TIMEOUT;
    const struct k32_frame *f = &current.final.core;
    bool ok = kernel_canary == CANARY &&
        current.final.esp == K32_USER_TOP - (native && !timeout ? 20u : 0u) &&
        (f->eflags & 0x3202) == K32_USER_ENTRY_FLAGS && current.run.budget == budget;
    if (native && timeout)
        ok = ok && run == K_ETIMEDOUT && current.run.reason == K32_USER_TIMED_OUT &&
             f->vector == K32_IRQ0_VECTOR && !f->error && f->eip >= expected_entry &&
             f->eip < K32_NATIVE_LOOP_END && current.run.delivered == budget;
    else if (native)
        ok = ok && run == K_OK && current.run.reason == K32_USER_EXITED &&
             f->vector == BSD32_GATE && !f->error && f->eip == K32_NATIVE_AFTER_EXIT &&
             current.run.status == 0x37;
    else if (fault)
        ok = ok && run == K_EFAULT && current.run.reason == K32_USER_FAULTED &&
             f->vector == 14 && f->error == (readonly ? 7u : 4u) &&
             f->eip == expected_entry && current.cr2 == (readonly ? K32_APP_START : K32_ELF_GUARD);
    else if (timeout)
        ok = ok && run == K_ETIMEDOUT && current.run.reason == K32_USER_TIMED_OUT &&
             f->vector == K32_IRQ0_VECTOR && !f->error && f->eip >= expected_entry &&
             f->eip < (noisy ? K32_APP_ELF32_PING_TIMEOUT_END : K32_APP_ELF32_TIMEOUT_END) &&
             current.run.delivered == budget && (current.pings != 0) == noisy;
    else {
        bool normal = expected_entry == K32_APP_START;
        ok = ok && run == K_OK && current.run.reason == K32_USER_EXITED &&
             f->vector == K32_USER_GATE && !f->error && f->eip == K32_APP_ELF32_AFTER_EXIT &&
             current.run.status == (normal ? K32_USER_RESULT : (uint32_t)K_ETIMEDOUT) &&
             (!normal || (current.pings && current.spin_irqs && current.irq_sample.core.ebx == K32_USER_ARG));
    }
    if (!timeout) ok = ok && current.run.delivered < budget;

    field(hal, native ? "K32 NATIVE result entry=" : "K32 ELF result entry=", (uint32_t)elf_image.entry);
    field(hal, " reason=", current.run.reason);
    field(hal, " status=", current.run.status);
    field(hal, " cr2=", current.cr2);
    field(hal, " pings=", current.pings);
    field(hal, " irqs=", current.run.delivered);
    field(hal, " budget=", budget);
    field(hal, " ksp=", current.kernel_sp);
    frame_log(hal, &current.final);
    k_log(hal, "\n");
    if (current.spin_irqs) {
        k_log(hal, "K32 ELF IRQ");
        frame_log(hal, &current.irq_sample);
        k_log(hal, "\n");
    }
    error = finish_elf(pmm, &loader, &services, baseline, hal);
    if (error || !ok) return error ? error : K_EFAULT;
    field(hal, native ? "K32 NATIVE cleanup available=" : "K32 ELF cleanup available=", pmm->available);
    k_log(hal, "\n");
    return K_OK;
}

static int startup_alias(const void *context, uint32_t va, unsigned char **alias)
{
    /* A missing/RO page in the loader's fixed stack is also corruption. */
    return k32_vm_elf_alias(context, &elf_image, va, true, alias) ? K32_VM_CORRUPT : K_OK;
}

static int verify_argv(struct k_pmm *pmm, const struct k_hal *hal, unsigned id,
                       size_t argc, const struct k32_arg *args, unsigned char *mutate,
                       int rejected, unsigned reason)
{
    struct k_hal loader = elf_loader(hal, false);
    struct k_services services = {0};
    uint32_t baseline = pmm->available, sp = 0;
    int error = k_image_load(&elf_image, pmm, &loader, k32_argv_blob, K32_ARGV_BYTES, &services);
    if (error) return error;

    const struct k32_vm *vm = k32_hal_elf_vm();
    bool ok = elf_image.entry == K32_ARGV_START && elf_image.stack == K32_USER_TOP &&
              elf_image.page_count == K32_ARGV_PAGES && services.span_count == 3;
    /* Every reused stack page, including the page that held the prior argv
       table, must be zero before constructing a new launch. */
    if (ok)
        for (uint32_t va = K32_USER_TOP - 4 * K_PAGE_SIZE;
             va < K32_USER_TOP && ok; va += K_PAGE_SIZE) {
            unsigned char *page;
            if (startup_alias(vm, va, &page)) { ok = false; break; }
            for (size_t i = 0; i < K_PAGE_SIZE; ++i)
                if (page[i]) { ok = false; break; }
        }
    int setup = ok ? k32_startup_prepare(K32_ELF_GUARD + K_PAGE_SIZE, K32_USER_TOP, argc, args,
                                         startup_alias, vm, &sp) : K32_VM_CORRUPT;
    if (setup) {
        ok = ok && setup == rejected && !sp && current.run.reason == K32_USER_IDLE &&
             !k32_saved_kernel_sp;
        field(hal, "K32 ARGV rejected case=", id);
        field(hal, " error=", setup);
        k_log(hal, "\n");
    } else if (!rejected) {
        argv_expect(args, argc);
        if (mutate) *mutate = 'X';
        field(hal, "K32 ARGV start case=", id);
        field(hal, " argc=", argc);
        field(hal, " initial_esp=", sp);
        k_log(hal, "\n");
        argv_hal = hal;
        current.native = (struct k32_native){vm, &elf_image, argv_console};
        uint32_t budget = reason == K32_USER_TIMED_OUT ? 4 : DEFAULT_BUDGET;
        int run = run_application((uint32_t)elf_image.entry, sp, 0, 0, budget);
        const struct k32_frame *f = &current.final.core;
        ok = ok && current.run.reason == reason && kernel_canary == CANARY &&
             (f->cs & 0xffff) == K32_USER_CS && (current.final.ss & 0xffff) == K32_USER_DS;
        if (reason == K32_USER_EXITED)
            ok = ok && !run && f->vector == BSD32_GATE && f->eip == K32_ARGV_AFTER_EXIT &&
                 current.final.esp == sp - 20 && current.run.status == 0x50 + argc &&
                 argv_output_matches && argv_written == argv_expected_size;
        else if (reason == K32_USER_FAULTED)
            ok = ok && run == K_EFAULT && f->vector == 14 && f->error == 4 &&
                 f->eip == K32_ARGV_ARGV_FAULT && current.cr2 == K32_ELF_GUARD &&
                 argv_output_matches && argv_written == argv_expected_size;
        else
            ok = ok && run == K_ETIMEDOUT && f->vector == K32_IRQ0_VECTOR &&
                 current.run.delivered == budget && f->eip == K32_ARGV_ARGV_SPIN &&
                 argv_output_matches && argv_written == argv_expected_size;
        if (argv_output_matches && argv_written == argv_expected_size) {
            field(hal, "K32 ARGV output verified case=", id);
            field(hal, " bytes=", argv_written);
            k_log(hal, "\n");
        }
        field(hal, "K32 ARGV result case=", id);
        field(hal, " reason=", current.run.reason);
        field(hal, " status=", current.run.status);
        field(hal, " cr2=", current.cr2);
        field(hal, " irqs=", current.run.delivered);
        field(hal, " budget=", current.run.budget);
        field(hal, " ksp=", current.kernel_sp);
        frame_log(hal, &current.final);
        k_log(hal, "\n");
    } else ok = false;

    error = finish_elf(pmm, &loader, &services, baseline, hal);
    if (error || !ok) return error ? error : setup == K32_VM_CORRUPT ? setup : K_EFAULT;
    field(hal, "K32 ARGV cleanup available=", baseline);
    k_log(hal, "\n");
    return K_OK;
}

static int argv_acceptance(struct k_pmm *pmm, const struct k_hal *hal)
{
    if ((uintptr_t)k32_argv_blob_end - (uintptr_t)k32_argv_blob != K32_ARGV_BYTES) return K_EFAULT;
    field(hal, "K32 ARGV blob bytes=", K32_ARGV_BYTES);
    k_log(hal, " sha256=" K32_ARGV_SHA256 "\n");

    unsigned char mutable[] = "caller path";
    const struct k32_arg varied[] = {{mutable, sizeof(mutable) - 1}, {NULL, 0},
                                      {(const unsigned char *)"\xd1\x97", 2}};
    unsigned char long_arg[BSD32_ARG_BYTES_MAX - BSD32_ARG_MAX];
    memset(long_arg, 'Z', sizeof(long_arg));
    struct k32_arg maximum[BSD32_ARG_MAX] = {{long_arg, sizeof(long_arg)}};
    const struct k32_arg fault = {(const unsigned char *)"!", 1};
    const struct k32_arg spin = {(const unsigned char *)"~", 1};
    const struct k32_arg invalid = {(const unsigned char *)"a\0b", 3};
    const struct k32_arg next = {(const unsigned char *)"next", 4};
    int error = verify_argv(pmm, hal, 0, 0, NULL, NULL, K_OK, K32_USER_EXITED);
    if (!error) error = verify_argv(pmm, hal, 1, 3, varied, mutable, K_OK, K32_USER_EXITED);
    if (!error) error = verify_argv(pmm, hal, 2, BSD32_ARG_MAX, maximum, NULL, K_OK, K32_USER_EXITED);
    /* Position the table itself across the top two pages. */
    maximum[0].length -= 24;
    if (!error) error = verify_argv(pmm, hal, 3, BSD32_ARG_MAX, maximum, NULL, K_OK, K32_USER_EXITED);
    if (!error) error = verify_argv(pmm, hal, 4, 1, &invalid, NULL, K_EINVAL, K32_USER_IDLE);
    if (!error) error = verify_argv(pmm, hal, 5, 1, &fault, NULL, K_OK, K32_USER_FAULTED);
    if (!error) error = verify_argv(pmm, hal, 6, 1, &spin, NULL, K_OK, K32_USER_TIMED_OUT);
    if (!error) error = verify_argv(pmm, hal, 7, 1, &next, NULL, K_OK, K32_USER_EXITED);
    if (!error) k_log(hal, "K32 ARGV all cases and restarts OK\n");
    return error;
}

static void set_entry(unsigned char *elf, uint32_t entry)
{
    for (unsigned i = 0; i < 4; ++i)
        elf[24 + i] = (unsigned char)(entry >> (8 * i));
}

static int elf_space_run(const struct k_image *owned, const struct k_hal *hal)
{
    current.native = (struct k32_native){k32_hal_elf_vm(), owned, hal->write};
    int error = run_application((uint32_t)owned->entry, (uint32_t)owned->stack, 0, 0, DEFAULT_BUDGET);
    if (error || current.run.reason != K32_USER_EXITED || current.run.status != 0x37 ||
        current.final.core.vector != BSD32_GATE || current.final.core.eip != K32_NATIVE_AFTER_EXIT)
        return K_EFAULT;
    field(hal, "K32 ELF space result irqs=", current.run.delivered);
    k_log(hal, "\n");
    memset(&current, 0, sizeof(current));
    return K_OK;
}

static int elf_spaces_acceptance(struct k_pmm *pmm, const struct k_hal *hal)
{
    const uint32_t baseline = pmm->available;
    const size_t pages = (sizeof(struct k_image) + K_PAGE_SIZE - 1) / K_PAGE_SIZE;
    struct k32_elf_space inactive = {0};
    uint64_t physical;
    int error = k_pages_alloc(pmm, pages, &physical);
    if (error) return error;
    error = k32_vm_elf_space_create(k32_hal_elf_vm(), &inactive);
    if (error) return k_pages_free(pmm, physical, pages) ? K_EFAULT : error;
    struct k_image *second = hal->phys_to_virt(physical);
    if (!second) return K_EFAULT;
    memset(second, 0, sizeof(*second));
    const struct k_hal loader = elf_loader(hal, false);
    struct k_services services = {0};
    unsigned char *first_data, *second_data;
    if (k_image_load(&elf_image, pmm, &loader, k32_native_blob, K32_NATIVE_BYTES, &services) ||
        k32_vm_elf_alias(k32_hal_elf_vm(), &elf_image, K32_NATIVE_DATA, true, &first_data) ||
        k32_hal_elf_space_swap(&inactive) ||
        k_image_load(second, pmm, &loader, k32_native_blob, K32_NATIVE_BYTES, &services) ||
        k32_vm_elf_alias(k32_hal_elf_vm(), second, K32_NATIVE_DATA, true, &second_data) ||
        first_data == second_data || *first_data || *second_data)
        return K_EFAULT;
    *first_data = 0xaa;
    if (elf_space_run(second, hal) || *second_data != BSD32_VERSION || *first_data != 0xaa ||
        k32_hal_elf_space_swap(&inactive))
        return K_EFAULT;
    *second_data = 0xbb;
    if (elf_space_run(&elf_image, hal) || *first_data != BSD32_VERSION || *second_data != 0xbb ||
        k_image_unload(&elf_image, pmm, &loader) || k32_hal_elf_space_swap(&inactive) ||
        k_image_unload(second, pmm, &loader) || k32_hal_elf_space_swap(&inactive) ||
        k32_vm_elf_space_destroy(k32_hal_elf_vm(), &inactive) || k_pages_free(pmm, physical, pages) ||
        pmm->available != baseline)
        return K_EFAULT;
    k_log(hal, "K32 ELF distinct CPL3 data, shared supervisor and page recovery OK\n");
    return K_OK;
}

static int elf_acceptance(struct k_pmm *pmm, const struct k_hal *hal)
{
    if ((uintptr_t)k32_elf_blob_end - (uintptr_t)k32_elf_blob != K32_APP_BYTES) return K_EFAULT;
    field(hal, "K32 ELF blob bytes=", K32_APP_BYTES);
    k_log(hal, " sha256=" K32_APP_SHA256 "\n");

    uint32_t baseline = pmm->available;
    uint64_t dirty;
    if (k_pages_alloc(pmm, K32_APP_PAGES, &dirty)) return K_ENOMEM;
    void *alias = hal->phys_to_virt(dirty);
    if (alias) memset(alias, 0xa5, K32_APP_PAGES * K_PAGE_SIZE);
    if (k_pages_free(pmm, dirty, K32_APP_PAGES) || !alias) return K_EFAULT;

    int error = verify_elf(pmm, hal, k32_elf_blob, K32_APP_START, DEFAULT_BUDGET, K_OK, false);
    unsigned char variant[K32_APP_BYTES];
    memcpy(variant, k32_elf_blob, sizeof(variant));
    /* Select each linked alternate entry in the file header before loading. */
    const uint32_t probes[] = {K32_APP_ELF32_FAULT, K32_APP_ELF32_FAULT_RO};
    for (size_t i = 0; !error && i < sizeof(probes) / sizeof(probes[0]); ++i) {
        set_entry(variant, probes[i]);
        error = verify_elf(pmm, hal, variant, probes[i], DEFAULT_BUDGET, K_OK, false);
        if (!error) error = verify_elf(pmm, hal, k32_elf_blob, K32_APP_START, DEFAULT_BUDGET, K_OK, false);
    }
    const struct { uint32_t entry, budget; } timeouts[] = {
        {K32_APP_ELF32_TIMEOUT, 1}, {K32_APP_ELF32_PING_TIMEOUT, 3},
        {K32_APP_ELF32_TIMEOUT, 4}, {K32_APP_ELF32_PING_TIMEOUT, 2},
        {K32_APP_ELF32_EXIT_TIMEOUT_CODE, DEFAULT_BUDGET},
    };
    for (size_t i = 0; !error && i < sizeof(timeouts) / sizeof(timeouts[0]); ++i) {
        set_entry(variant, timeouts[i].entry);
        error = verify_elf(pmm, hal, variant, timeouts[i].entry, timeouts[i].budget, K_OK, false);
        if (!error) error = verify_elf(pmm, hal, k32_elf_blob, K32_APP_START, DEFAULT_BUDGET, K_OK, false);
    }
    variant[7] = 0; /* foreign OSABI */
    if (!error) error = verify_elf(pmm, hal, variant, 0, 0, K_EINVAL, false);
    if (!error) error = verify_elf(pmm, hal, k32_elf_blob, K32_APP_START, DEFAULT_BUDGET, K_OK, false);
    if (error) return error;

    const uint32_t hold = baseline - (K32_APP_PAGES - 2);
    uint64_t reserved;
    if (k_pages_alloc(pmm, hold, &reserved)) return K_EFAULT;
    error = verify_elf(pmm, hal, k32_elf_blob, 0, 0, K_ENOMEM, false);
    if (k_pages_free(pmm, reserved, hold) || pmm->available != baseline) return K_EFAULT;
    if (!error) error = verify_elf(pmm, hal, k32_elf_blob, K32_APP_START, DEFAULT_BUDGET, K_OK, false);
    if (!error) error = verify_elf(pmm, hal, k32_elf_blob, 0, 0, K_EBUSY, false);
    if (!error) error = verify_elf(pmm, hal, k32_elf_blob, K32_APP_START, DEFAULT_BUDGET, K_OK, false);
    if (error) return error;
    k_log(hal, "K32 ELF all cases and restarts OK\n");

    _Static_assert(K32_NATIVE_BYTES <= K32_APP_BYTES, "reuse the acceptance fixture scratch");
    if ((uintptr_t)k32_native_blob_end - (uintptr_t)k32_native_blob != K32_NATIVE_BYTES) return K_EFAULT;
    field(hal, "K32 NATIVE blob bytes=", K32_NATIVE_BYTES);
    k_log(hal, " sha256=" K32_NATIVE_SHA256 "\n");
    error = verify_elf(pmm, hal, k32_native_blob, K32_NATIVE_START, DEFAULT_BUDGET, K_OK, true);
    memcpy(variant, k32_native_blob, K32_NATIVE_BYTES);
    set_entry(variant, K32_NATIVE_LOOP);
    if (!error) error = verify_elf(pmm, hal, variant, K32_NATIVE_LOOP, 3, K_OK, true);
    if (!error) error = verify_elf(pmm, hal, k32_native_blob, K32_NATIVE_START, DEFAULT_BUDGET, K_OK, true);
    if (error) return error;
    k_log(hal, "K32 NATIVE all cases and restarts OK\n");
    error = argv_acceptance(pmm, hal);
    return error ? error : elf_spaces_acceptance(pmm, hal);
}
#endif

int k32_user_acceptance(struct k_pmm *pmm, const struct k_hal *hal)
{
    const struct test_case tests[] = {
        {k32_app_start, NULL, K32_USER_GATE, 0, 0},
        {k32_app_read, k32_fault_read, 14, 5, 1},
        {k32_app_write, k32_fault_write, 14, 7, 1},
        {k32_fault_ro, k32_fault_ro, 14, 7, K32_USER_CODE},
        {k32_app_alias, k32_fault_alias, 14, 5, 2},
        {k32_fault_guard, k32_fault_guard, 14, 4, K32_USER_GUARD},
        {k32_fault_cli, k32_fault_cli, 13, 0, 0},
        {k32_app_out, k32_fault_out, 13, 0, 0},
        {k32_fault_gate, k32_fault_gate, 13, K32_USER_CLOSED_GATE * 8 + 2, 0},
        {k32_app_div, k32_fault_div, 0, 0, 0},
    };
    size_t size = (uintptr_t)k32_app_end - (uintptr_t)k32_app_start;
    if (!size || size > K_PAGE_SIZE || !k32_user_install_gdt() || hal->timer_start(K_TIMER_HZ) != K_OK)
        return K_EFAULT;
    k_log(hal, "K32 USER timer started\n");
    field(hal, "K32 USER infrastructure gdt=", (uintptr_t)user_gdt);
    field(hal, " tss=", (uintptr_t)&user_tss);
    field(hal, " stack=", (uintptr_t)user_entry_stack);
    field(hal, " top=", stack_top());
    field(hal, " canary=", (uintptr_t)&kernel_canary);
    k_log(hal, "\n");

    /* Exit and each fault must leave a runnable, reusable address space. */
    int error = K_OK;
#ifdef K32_VM86_TEST
    error = k32_vm86_probe(pmm, hal, stack_top());
#endif
    if (!error) error = verify_run(pmm, hal, size, 0, &tests[0]);
    for (unsigned i = 0; !error && i < sizeof(tests)/sizeof(tests[0]); ++i) {
        error = verify_run(pmm, hal, size, i, &tests[i]);
        if (i && !error) error = verify_run(pmm, hal, size, 0, &tests[0]);
    }
    if (!error) k_log(hal, "K32 USER all cases and restarts OK\n");
#ifdef K32_ELF32
#ifdef K32_DISK
#ifdef K32_SHELL
    if (!error) k32_shell(pmm, hal);
#else
    if (!error) error = k32_disk_acceptance(pmm, hal);
#endif
#else
    if (!error) error = elf_acceptance(pmm, hal);
#endif
#endif
    k32_pit_stop();
    if (!error && k32_pic_irq0_in_service()) error = K_EFAULT;
    field(hal, "K32 USER timer stopped ticks=", (uint32_t)hal->ticks());
    k_log(hal, "\n");
    return error;
}
