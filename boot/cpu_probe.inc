/* SPDX-License-Identifier: BSD-2-Clause */
.macro read_cpu_flags
    pushf
    popw %ax
.endm

.set BIOS_PROFILE_CLASSIC, 1
.set BIOS_PROFILE_ADVANCED, 2
.set BIOS_PROFILE_64, 3

.macro read_cpu_eflags
    pushfl
    popl %eax
.endm

.macro read_cpuid
    .arch i586
    cpuid
    .arch i386
.endm

/* Return the highest CPU-supported profile in AX. Preserve FLAGS and
 * all other registers, including DL. The caller enters with IF clear.
 * Media, memory and other profile requirements are checked separately.
 */
.macro bios_boot_profile sample=read_cpu_flags, sample_id=read_cpu_eflags, query=read_cpuid
    pushf
    pushw %di
    require_386 .Lclassic\@, \sample
    .arch i386
    pushl %ebx
    pushl %ecx
    pushl %edx

    /* Only CPUs that can toggle EFLAGS.ID can execute CPUID here. */
    pushfl
    popl %ecx
    movl %ecx, %eax
    xorl $0x00200000, %eax
    pushl %eax
    popfl
    \sample_id
    pushl %ecx
    popfl
    xorl %ecx, %eax
    testl $0x00200000, %eax
    jz .Ladvanced\@

    movl $0x80000000, %eax
    \query
    cmpl $0x80000001, %eax
    jb .Ladvanced\@
    movl $0x80000001, %eax
    \query
    testl $0x20000000, %edx
    jz .Ladvanced\@
    movw $BIOS_PROFILE_64, %ax
    jmp .Lrestore386\@
.Ladvanced\@:
    movw $BIOS_PROFILE_ADVANCED, %ax
.Lrestore386\@:
    popl %edx
    popl %ecx
    popl %ebx
    .arch i8086
    jmp .Lprofile_done\@
.Lclassic\@:
    movw $BIOS_PROFILE_CLASSIC, %ax
.Lprofile_done\@:
    popw %di
    popf
.endm

/* On rejection DI holds original FLAGS for the caller to restore. */
.macro require_386 reject, sample=read_cpu_flags
    /* FLAGS bits 12..15 are fixed high on 8086/8088. On 286 they
     * cannot be set in real mode. On 386+ they can be changed.
     * No CPUID, PUSH SP quirk, 32-bit operand or immediate PUSH needed.
     */
    pushf
    popw %di
    movw %di, %ax
    andw $0x0fff, %ax
    pushw %ax
    popf
    \sample
    andw $0xf000, %ax
    cmpw $0xf000, %ax
    je \reject
    movw %di, %ax
    orw $0xf000, %ax
    pushw %ax
    popf
    \sample
    andw $0xf000, %ax
    jz \reject
    pushw %di
    popf
.endm
