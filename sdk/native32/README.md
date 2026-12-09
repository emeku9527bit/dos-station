# DOS Station Native32 SDK

The SDK targets little-endian EM_386 ELF32 ET_EXEC with elf-dos OSABI
0xB5. The C startup reads argc and argv from the Kernel32 startup-v1
block, calls the application entry point, and returns its status through
`process_exit`.

Set CC and LD to GNU tools that target i386 ELF on your host. Run the
script from the station source tree. Paths passed to it can be absolute
or relative to the calling directory.

```sh
CC=i686-elf-gcc LD=i686-elf-ld NATIVE32_ABI=2 NATIVE32_MAIN=1 \
  sh tools/build_native32.sh myapp.c build/MYAPP.ELF
```

Use `<bsd/native32.h>` for the v1 register ABI or `<bsd/native32_v2.h>`
for the v2 packet ABI. The default entry point is
`int bsd32_main(int argc, char **argv)`. Set `NATIVE32_MAIN=1` for
`int main(int argc, char **argv)`. The tool generates the syscall and
wire headers before compiling the program. [ABI registry](../../abi/README.md)

To link against SDK shared libraries, append `build/apps/LIBC.SO` or
`build/apps/LIBM.SO` to the compile command after the output path.
Install the libraries on the B: root under their uppercase SONAMEs.
`LIBM.SO` uses the x87 ABI. Programs calling it use `NATIVE32_FPU=1`.

Run `ELFTRUST` from the DOS Station serial shell to inspect the session's
approvals. Approve the staged executable and each custom library by path
and SHA-256 before running the application with `RUN B:\MYAPP.ELF`.
[Build and launch](../../README.md)
