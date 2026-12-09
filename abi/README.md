# Native elf-dos syscall registry (draft)

The authoritative policy is `docs/elf-dos-SPECIFICATION.md` (ABI-001/002 and REV5-ABI-001–REV5-ABI-004).
`abi/syscalls.csv` is the **single machine-readable source for proposed syscall IDs**. All entries currently have status PROPOSED; **no entry is guaranteed to be implemented**. Do not ship headers as a stable ABI until the register conventions, layout and tests are approved.

Fields: number (hex), name, args (ordered symbolic parameters), status. Argument types, pointer direction, size/alignment, register allocation, clobbers, error codes, 32/64-bit structure layouts and concurrency semantics are still to be finalized. Do not infer these from the symbolic arguments.

The native 32/64-bit service namespace is distinct from DOS INT 21h AH function numbers and DOS AX/CF error results. DOS compatibility translates through a separately tested adapter.

Run `python3 tools/check_syscall_registry.py` to check registry uniqueness and numbering. **This is a schema check, not an executable kernel/application conformance test.**

System V AMD64 function calling conventions are permitted without POSIX dependencies under REV6-ABI-001–REV6-ABI-004. This registry still defines proposed native elf-dos services; adopting a function convention neither freezes these IDs nor imports a foreign syscall ABI. Verify stack/assembly boundaries and runtime dependencies per component.

The [Kernel32 ELF32 acceptance profile](../docs/KERNEL32-ELF32-2026-11-17.md)
uses an experimental register-only PING/EXIT gate at INT 0x81. Its
startup and test protocol do not assign entries in this registry.

## Experimental profile coverage

| Profile | Implemented and tested |
|---|---|
| Kernel32 ELF32, INT 0x80 | Registry entries abi_version, write and process_exit. See the [Kernel32 native contract](../docs/NATIVE32-ABI.md). |
| Kernel32 ELF32 v2, INT 0x80 | Experimental abi_version, system_version, abi_query, log_write, open, close, read, seek, flush, stat, handle_stat, read_at, write_at, resize, unlink, rename, attrs_set, times_set, handle_dup, handle_get_flags, handle_set_flags, dir_open, dir_next, cwd_get, cwd_set, drive_get, drive_set, volume_list, volume_info, volume_flush, mem_alloc, mem_free, mem_info, console_open, file and console read/write, process_exit, process_id and startup_get. See [Native32 v2](../docs/NATIVE32-ABI.md#native32-v2) and the generated wire schema in [native32-v2.json](native32-v2.json). |
| Native64, INT 0x80 | Existing [Native64 prototype](../docs/NATIVE-KERNEL-ABI.md) using its own numbering and registers. |
| Native64 v2, INT 0x80 | Experimental file and descriptor calls `0x0100–0x0113`, memory calls `0x0300–0x030B` and process and thread calls `0x0400–0x0411`. `startup_get` supports both base request layouts. [Combined qualification](../docs/DEVELOPMENT-CHECKPOINT.md) · [Memory contracts](../docs/adr/ADR-NATIVE64-V2-MEMORY.md) |
| Native64 v2 applications | Fixed-mode display enumeration, open, info and synchronous rectangle copy, plus FAT16 root iteration and a monotonic clock. [Display contract](../docs/adr/ADR-NATIVE64-V2-DISPLAY.md) · [Native applications](../docs/NATIVE-APPS-KERNEL64.md#experimental-native64-v2-services) |

The optional Kernel32 BIOS VBE profile additionally implements the four
fixed-mode display calls and monotonic `clock_get` from the shared
wire schema. [Kernel32 display ABI and profile](../docs/adr/ADR-KERNEL32-VBE.md#native32-v2-services)

The opt-in Kernel32 process profile uses the shared `process_spawn` and
`process_wait` records for a single cooperative child. It also provides
the experimental `wait_many` console subset and monotonic `clock_get`.
[Native32 profile contracts](../docs/adr/ADR-NATIVE32-CHILD-PROCESS.md)

Native64 v2 includes process-local manual-reset events (`0x0703–0x0705`)
and `wait_many` for up to eight console READABLE or event SIGNALED
items, with an optional readiness bitmap reply. The wire records and
numbers remain experimental. [Event and wait contract](../docs/adr/ADR-NATIVE64-V2-CONSOLE.md#full-readiness-snapshot--2026-11-30)

The Kernel32 v1 and v2 subsets have host and QEMU runtime evidence. Global
registry status remains PROPOSED while the interfaces are experimental.

The [Classic16 E16 v1 profile](../docs/elf-dos-SPECIFICATION.md#elf16-v1-for-classic16)
uses a loader-provided far service call with its own selectors. The wire
format has host evidence under ABI-006. The call and startup conventions
have Classic16 guest evidence under [ABI-008](../docs/adr/ADR-ELF16-LAUNCH.md#classic16-loader-verification).


## Codex planning reference — 2026-11-18

The owner approved [the native syscall design catalogue](../docs/elf-dos-syscalls-draft-2026-11-18.md) as the required planning reference for native services, SDK/ABI work and native ports (SYSCALL-PLAN-001–004). It contains 138 PROPOSED calls and preserves the names/IDs of all 18 entries present when that reference was approved. Use its semantic contracts and staged dependencies; do not describe its 120 additional proposals as already registered or implemented.

`syscalls.csv` remains the current machine-readable proposal registry. Migrating the full catalogue requires a coordinated schema, specification, validator, generated-SDK and conformance-test change. The validator accepts IDs through 0x08FF and the registered UI calls at 0x0A00, 0x0A03–0x0A05 and 0x0A08. The 0x0900–0x09FF gap remains unassigned. The ELF loader selects the Native64 syscall ABI explicitly. The registered UI entries have PROPOSED status.
