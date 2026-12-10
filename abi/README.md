# DOS Station native syscall registry

The Native32 ABI is experimental. [syscalls.csv](syscalls.csv) assigns
proposed service numbers. [native32-v2.json](native32-v2.json) defines
the versioned packet layouts and the service groups available for builds.
The Native32 SDK generates headers from both files.

Kernel32 dispatches native calls through INT 80h. ABI v1 uses registers.
ABI v2 receives bounded request and reply packets and supports querying
the running kernel for individual services. DOS INT 21h runs through the
separate VM86 monitor and uses the DOS register and carry-flag conventions.

The foreground service can spawn one cooperative child per process, up to two
levels of children. The ELF format
uses `FORMAT_ELF` and ABI profile 2. OML uses `FORMAT_DOS_MZ` with ABI
profile 0 and a read-only executable handle on B:. The optional second
argument carries up to 126 bytes of DOS command tail. The kernel stages
the referenced bytes and checks the MZ layout before it creates a VM86
execution context. `process_wait` reports the DOS exit status or a guest
fault. See the [SDK](../sdk/native32/README.md).

## Native32 atomic file replacement

The proposed Native32 v2 `file_replace` service at `0x0116` supports the
`COMMAND.ELF WRITE` operation. `abi_query` reports a 40-byte request, zero
reply bytes and a 4,096-byte payload limit. The fields after the versioned
header are the user path address and length, followed by the user buffer
address and length. A zero-length buffer uses a null address.

The path resolves to a regular root file on prepared FAT16 B:. The service
snapshots the input and uses the existing journaled replacement to create
the file or publish its complete contents. It checks the caller and its
foreground ancestors for open references or execution from the target file.
It returns the storage error, including `UNCERTAIN` on ambiguous publication.
The volume geometry can impose a smaller limit than the ABI.


## Native32 foreground input and display

The current `input_open` proposal at `0x0A09` accepts pointer class 2 and
flags 0. It returns one foreground PS/2 stream per process or `NO_DEVICE`
when the auxiliary port is unavailable. `input_read` at `0x0A0A` uses
deadline 0 for a nonblocking read and accepts between one and 16 aligned,
24-byte versioned event records. The reply gives the count and a loss
indicator. Events carry signed relative movement in screen coordinates and
the current left, right and middle button bits (1, 2 and 4). Queue loss or
hardware overflow sets the indicator. An empty stream returns `AGAIN`.

`wait_many` supports `WAIT_READABLE` on one console and one pointer stream.
It returns the first ready item's index in request order. With neither
source ready it observes the existing absolute monotonic deadline, zero
for polling, or `UINT64_MAX` for an indefinite wait.

A display opened with `DISPLAY_RESTORE_CONSOLE` restores the text console
when its final handle is closed after presenting graphics. This flag is
used by Desktop for its explicit Exit action.

## Native32 PCM and decoder memory

The DOS Station profile provides `pcm_open` at `0x0A0B`. It takes a
48,000 Hz rate and two channels and returns an exclusive write handle
for interleaved signed 16-bit little-endian samples. Each write accepts
whole stereo frames up to 4,096 bytes. A full queue reports `AGAIN`.
`flush` reports `AGAIN` while the device is still playing queued
samples. The last close or process exit stops the stream. The driver
copies samples into its own DMA buffers.

The `MEM_ALLOC_BULK` flag on `mem_alloc` admits one private allocation
of up to 8 MiB per process in the DOS Station profile. Video uses this
range for its decoder. `mem_free` or process exit returns the pages.
