# DOS Station native syscall registry

The Native32 ABI is experimental. [syscalls.csv](syscalls.csv) assigns
proposed service numbers. [native32-v2.json](native32-v2.json) defines
the versioned packet layouts and the service groups available for builds.
The Native32 SDK generates headers from both files.

Kernel32 dispatches native calls through INT 80h. ABI v1 uses registers.
ABI v2 receives bounded request and reply packets and supports querying
the running kernel for individual services. DOS INT 21h runs through the
separate VM86 monitor and uses the DOS register and carry-flag conventions.

The foreground service can spawn one cooperative child. The ELF format
uses `FORMAT_ELF` and ABI profile 2. OML uses `FORMAT_DOS_MZ` with ABI
profile 0 and a read-only executable handle on B:. The optional second
argument carries up to 126 bytes of DOS command tail. The kernel stages
the referenced bytes and checks the MZ layout before it creates a VM86
execution context. `process_wait` reports the DOS exit status or a guest
fault. See the [SDK](../sdk/native32/README.md).
