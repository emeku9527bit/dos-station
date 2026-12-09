/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_KERNEL_H
#define BSD_KERNEL_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#define K_BOOT_VERSION 2u
#define K_HAL_VERSION 1u
#define K_PAGE_SIZE 4096u
#define K_TIMER_HZ 100u
#define K_MAX_PAGES 65536u
#define K_MAX_RANGES 64u
#define K_MAX_TASKS 16u
#define K_MAX_FILES 8u
#define K_FILE_CAPACITY 1024u
#define K_OK 0
#define K_EINVAL (-22)
#define K_ENOMEM (-12)
#define K_ENOSYS (-38)
#define K_ENOENT (-2)
#define K_EBUSY (-16)
#define K_ERANGE (-34)
#define K_EFAULT (-14)
#define K_ELOOP (-40)
#define K_ETIMEDOUT (-110)
#define K_VM_WRITE 1u
#define K_VM_EXEC 2u
#define K_VM_USER 4u
#define K_MEM_USABLE 1u
#define K_MEM_FRAMEBUFFER 2u
struct k_memory_range { uint64_t base, length; uint32_t type; };
struct k_framebuffer {
  void *pixels;
  uint64_t width, height, pitch, bytes;
  uint8_t bpp, red_shift, green_shift, blue_shift;
};
struct k_boot_info {
  uint32_t version, range_count;
  uint64_t allocation_floor;
  struct k_memory_range ranges[K_MAX_RANGES];
  struct k_framebuffer framebuffer;
};
/* Only this interface may depend on the CPU, firmware, board or bootloader.
 * Version 1: one boot CPU; interrupts may not call heap/scheduler/VFS APIs.
 * idle() must atomically enable interrupts and sleep (no missed-tick window).
 * phys_to_virt() maps only managed RAM, not arbitrary MMIO. */
struct k_block;
struct k_fat;
struct k_read_volume;
struct k_fat_replace_stream;
struct k_pmm;
struct k_services;
struct k_native_v2_process;
struct k_native_v2_file;
struct k_hal {
  uint32_t version;
  uint16_t elf_machine;
  const char *name;
  void (*write)(const char *bytes, size_t length);
  uintptr_t (*irq_save)(void);
  void (*irq_restore)(uintptr_t flags);
  void (*irq_enable)(void);
  void (*idle)(void);
  void (*stop)(void);
  int (*read_char)(void);
  uint64_t vm_base, vm_size;
  /* Optional larger window at vm_base for IOM v5. The page mapper must
   * accept this range. Zero means that only the ordinary window exists. */
  uint64_t iom_vm_size;
  int (*map_page)(uint64_t virtual_address, uint64_t physical_address, uint32_t flags);
  int (*unmap_page)(uint64_t virtual_address, uint64_t *physical_address);
  /* A permission change must preserve the physical page and leave the leaf
   * intact on error. Its new permissions take effect before return. */
  int (*protect_page)(uint64_t virtual_address, uint64_t physical_address,
                      uint32_t old_flags, uint32_t new_flags);
  /* Seal/restore the supervisor RAM alias of an exclusively owned frame. */
  int (*code_alias_write)(uint64_t physical_address, bool writable);
  void (*synchronize_code)(void);
  int (*enter_user)(uint64_t entry, uint64_t stack, uint64_t argument);
  int (*memory_ready)(struct k_pmm *memory);
  void (*bind_services)(struct k_services *services);
  uint64_t (*ticks)(void);
  int (*timer_start)(uint32_t hz);
  void *(*phys_to_virt)(uint64_t address);
  int (*storage)(struct k_pmm *,const struct k_hal *,struct k_block **);
  bool native32_v2; /* Opt in only for the i386 foreground loader. */
  bool iom_allowed;
  bool jep_allowed; /* Experimental foreground JEP admission in elf-dos-dev. */
  bool jem_jail;
  int (*enter_jem)(uint64_t entry, uint64_t stack, uint16_t port);
  bool (*jem_approve)(uint32_t resources, int status);
  /* Optional private read-only volume for the supervisor shell. */
  void (*usb_poll)(void);
  int (*usb_mount)(struct k_pmm *,const struct k_hal *);
  int (*usb_type)(const char *name);
  /* Zero queries the current USB instance, nonzero requires that instance. */
  struct k_fat *(*usb_volume)(uint64_t *instance,bool prepare_read);
  /* Pages owned by the console driver which it may retire during a read. */
  uint32_t (*console_dma_pages)(void);
  /* Observe input without consuming it. Called with interrupts masked. */
  bool (*console_readable)(void);
  /* Optional foreground deadline policy for an admitted Native64 console read. */
  void (*console_read_activity)(size_t transferred);
  void (*select_user_space)(unsigned slot);
  void (*prepare_child)(uint64_t entry,uint64_t stack);
  void (*prepare_user_thread)(uint64_t entry,uint64_t stack,uint64_t argument);
  void (*set_user_tls)(uint64_t base);
  /* Sample before USB data I/O. Then report a successful, nonempty read. */
  void (*usb_read_activity)(bool completed);
};
#if UINTPTR_MAX > UINT32_MAX
struct k_pmm_region {
  uint64_t base;
  uint32_t pages, first_free;
  uint32_t *runs;
};
#endif
struct k_pmm {
  uint64_t base; /* Single pool base, or the first region's base. */
  uint32_t pages, available;
  uint32_t first_free; /* Lowest free page index, or pages when full. */
  uint32_t runs[K_MAX_PAGES]; /* 0=free; count at start; UINT32_MAX=continuation */
#if UINTPTR_MAX > UINT32_MAX
  uint32_t region_count; /* Zero for the single-pool profile. */
  struct k_pmm_region regions[K_MAX_RANGES];
#endif
};
int k_boot_validate(const struct k_boot_info *boot);
int k_pmm_init(struct k_pmm *pmm, const struct k_boot_info *boot);
#if UINTPTR_MAX > UINT32_MAX
/* Larger maps reserve resident ownership metadata in usable RAM through
 * the HAL's linear physical alias. Failure leaves pmm and RAM unchanged. */
int k_pmm_init_regions(struct k_pmm *pmm, const struct k_boot_info *boot,
                       void *(*phys_to_virt)(uint64_t));
#endif
int k_pages_alloc(struct k_pmm *pmm, size_t count, uint64_t *address);
/* Allocate contiguous pages within one region, all strictly below limit.
 * On error, both the pool and the output address are unchanged. */
int k_pages_alloc_below(struct k_pmm *pmm, size_t count, uint64_t limit, uint64_t *address);
int k_pages_free(struct k_pmm *pmm, uint64_t address, size_t count);
struct k_heap_block;
struct k_heap { struct k_heap_block *first; uintptr_t base, end; };
int k_heap_init(struct k_heap *heap, void *arena, size_t bytes);
void *k_alloc(struct k_heap *heap, size_t size);
int k_free(struct k_heap *heap, void *pointer);
enum k_task_result { K_TASK_READY, K_TASK_SLEEP, K_TASK_DONE, K_TASK_WAIT };
typedef enum k_task_result (*k_task_entry)(void *context, uint64_t now, uint64_t *wake_at);
/* Auto-reset, coalescing event. Zero-initialize; use with one scheduler only;
 * keep alive until no task waits or holds an unread result. Cancellation or
 * task completion discards that task's unread result.
 * All event and scheduler calls require the same single-CPU cooperative context;
 * interrupt handlers and other CPUs must not access them. */
struct k_event { bool pending; };
struct k_task {
  k_task_entry entry;
  void *context;
  uint64_t wake_at, wait_deadline; /* A zero wait_deadline means no deadline. */
  uint32_t id;
  bool used, running;
  struct k_event *waiting, *delivered;
  int wait_result;
};
struct k_scheduler {
  struct k_task tasks[K_MAX_TASKS];
  uint64_t now;
  uint32_t next_id;
  size_t cursor;
  bool dispatching;
};
/* The caller keeps context alive until the task returns DONE or is cancelled.
 * Retirement clears the borrowed callback, context and event references. */
int k_task_add(struct k_scheduler *scheduler, k_task_entry entry, void *context, uint32_t *id);
int k_task_cancel(struct k_scheduler *scheduler, uint32_t id);
size_t k_tasks_run(struct k_scheduler *scheduler, uint64_t now, size_t budget);
/* Wait only from the running callback. K_OK consumes a signal; K_EBUSY
 * registers the wait, and the callback must return K_TASK_WAIT. On resume,
 * call the wait API again with the same event to consume the result. */
int k_event_wait(struct k_scheduler *scheduler, uint32_t task_id, struct k_event *event);
/* Absolute deadline in scheduler ticks. A pending signal is consumed before
 * checking a new deadline. Each pass, including with zero callback budget,
 * latches K_ETIMEDOUT for due waiters before invoking any callbacks. A
 * signal delivered before that pass wins. A latched result is consumed
 * once, before inspecting pending signals or applying a new deadline. */
int k_event_wait_until(struct k_scheduler *scheduler, uint32_t task_id,
                       struct k_event *event, uint64_t deadline);
/* Wake one registered task, or retain one signal if none is waiting. */
int k_event_signal(struct k_scheduler *scheduler, struct k_event *event);
struct k_file { char name[32]; unsigned char data[K_FILE_CAPACITY]; size_t size; bool used; };
struct k_vfs { struct k_file files[K_MAX_FILES]; };
int k_file_put(struct k_vfs *vfs, const char *name, const void *data, size_t size);
int k_file_get(const struct k_vfs *vfs, const char *name, void *data, size_t capacity, size_t *size);
/* Native ABI v1. A checked caller memory span is mandatory even without
 * accounts/access permissions. This dispatcher does not implement Linux ABI. */
#define K_NATIVE_LOG_MAX 4096u
enum k_syscall { K_SYS_ABI_VERSION=0, K_SYS_LOG=1, K_SYS_TICKS=2, K_SYS_ALLOC=3,
                 K_SYS_FREE=4, K_SYS_FILE_PUT=5, K_SYS_FILE_GET=6, K_SYS_EXIT=7,
                 K_SYS_DISK_READ=8,K_SYS_DISK_WRITE=9,K_SYS_DISK_CREATE=10,
                 K_SYS_DISK_TRUNCATE=11,K_SYS_DISK_UNLINK=12,K_SYS_DISK_FLUSH=13,K_SYS_DISK_SIZE=14,
                 K_SYS_CONSOLE_READ=15,K_SYS_DISK_LIST=16,K_SYS_SHELL_RUN=17,K_SYS_DISK_REPLACE=18,
                 K_SYS_SHELL_RUN_ARGS=19,K_SYS_DISK_REPLACE_STREAM=20 };
struct k_caller_span { uint64_t base, size; bool writable; };
enum { K_RUN_MAX_NAME=12, K_RUN_MAX_ARGS=16, K_RUN_MAX_TAIL=127,
       K_RUN_TEXT_BYTES=K_RUN_MAX_NAME+K_RUN_MAX_TAIL+2 };
struct k_run_request {
  char text[K_RUN_TEXT_BYTES];
  uint8_t offsets[K_RUN_MAX_ARGS];
  uint8_t count, used;
  char drive; /* The shell's source volume. Startup records still contain the leaf name. */
};
struct k_services {
  const struct k_hal *hal;
  struct k_heap *heap;
  struct k_vfs *vfs;
  struct k_fat *disk;
  struct k_read_volume *read_disk;
  int64_t (*read_disk_v1)(const struct k_services *,uint64_t,const uint64_t[4]);
  struct k_fat_replace_stream *replace_stream;
  struct k_native_v2_process *native_v2;
  int (*load_child)(struct k_fat *volume,const struct k_native_v2_file *file,
                    struct k_native_v2_process *child);
  void (*unload_child)(struct k_native_v2_process *child);
  const struct k_framebuffer *framebuffer;
  bool interactive;
  struct k_run_request pending_run;
  uintptr_t caller_base;
  size_t caller_size;
  struct k_caller_span spans[20];
  size_t span_count;
};
int64_t k_syscall(struct k_services *services, uint64_t number, const uint64_t args[4]);
void k_log(const struct k_hal *hal, const char *message);
void k_log_hex(const struct k_hal *hal, uint64_t value);
/* Bind a boot framebuffer alias to a reserved physical extent. */
bool k_framebuffer_bind(struct k_boot_info *boot, struct k_framebuffer mode, uint64_t physical);
/* Validate the pixel layout and extent before creating an alias. */
bool k_framebuffer_layout_valid(const struct k_framebuffer *framebuffer);
int k_framebuffer_mark(const struct k_framebuffer *framebuffer);
bool k_framebuffer_rect_valid(const struct k_framebuffer *framebuffer, uint32_t x, uint32_t y,
                              uint32_t width, uint32_t height, uint32_t source_pitch,
                              uint64_t source_bytes, uint32_t limit);
/* Copy a previously validated rectangle from little-endian XRGB8888. */
void k_framebuffer_blit(const struct k_framebuffer *framebuffer, uint32_t x, uint32_t y,
                        uint32_t width, uint32_t height, const unsigned char *pixels,
                        size_t source_pitch);
/* The resident owner table covers the largest admitted image and its stack. */
#define K_ELF_LOAD_PAGES 320u
#define K_IOM_LOAD_PAGES 32768u
#define K_IOM_FILE_LIMIT (128u * 1024u * 1024u)
#define K_IMAGE_STACK_PAGES 4u
#define K_ELF_IMAGE_PAGES (K_ELF_LOAD_PAGES + K_IMAGE_STACK_PAGES)
#ifdef __i386__
#define K_IMAGE_MAX_PAGES K_ELF_IMAGE_PAGES
#else
#define K_IMAGE_MAX_PAGES (K_IOM_LOAD_PAGES + K_IMAGE_STACK_PAGES)
#endif
/* Image ownership bit. Page-table HAL operations receive only K_VM_* flags. */
#define K_IMAGE_SEALED_CODE 16u
struct k_image_page { uint64_t virtual_address, physical_address; uint32_t flags; };
struct k_image {
  struct k_image_page pages[K_IMAGE_MAX_PAGES];
  size_t page_count;
  uint64_t entry, stack;
  uint8_t syscall_abi;
  int cleanup_error; /* Last failed unmap/free, with ownership still tracked. */
};
int k_image_load(struct k_image *image, struct k_pmm *pmm, const struct k_hal *hal,
                 const void *bytes, size_t size, struct k_services *services);
enum {
  K_IMAGE_DEV_ONLY = -1200, K_IMAGE_JAIL_REQUIRED = -1201,
  K_IMAGE_NO_DMA_MMIO = -1202, K_IMAGE_IOM_RESOURCE = -1203, K_IMAGE_JEP_DEV_ONLY = -1204
};
int k_image_load_monolith(struct k_image *, struct k_pmm *, const struct k_hal *,
                          const void *, size_t, struct k_services *);
/* The first 512 bytes are already read. Tail reads fill the requested span
 * completely or return a negative error. */
struct k_iom_file {
  const unsigned char *first_sector;
  size_t size;
  void *context;
  int (*read)(void *, uint32_t offset, void *, size_t);
};
int k_image_load_iom_v5(struct k_image *, struct k_pmm *, const struct k_hal *,
                        const struct k_iom_file *, struct k_services *);

/* Append zeroed data pages (read-only or writable) owned by this image.
 * The caller selects the range within its platform's admitted user window. */
int k_image_map_zero(struct k_image *, struct k_pmm *, const struct k_hal *,
                     uint64_t address, size_t pages, uint32_t flags);
/* Release an admitted image range whose pages are still mapped and owned. */
int k_image_release_range(struct k_image *, struct k_pmm *, const struct k_hal *,
                          uint64_t address, size_t pages);
int k_image_unload(struct k_image *image, struct k_pmm *pmm, const struct k_hal *hal);
struct k_diag_queue;
int k_image_load_diagnostic(struct k_image *image, struct k_pmm *pmm, const struct k_hal *hal,
    const void *bytes, size_t size, struct k_services *services, struct k_diag_queue *diagnostics,
    uint32_t context);
void k_kernel_run(const struct k_boot_info *boot, const struct k_hal *hal,
                  const void *program, size_t program_size,
                  const void *shell,size_t shell_size,
                  const void *docs,size_t docs_size, struct k_block *boot_volume);
#endif
