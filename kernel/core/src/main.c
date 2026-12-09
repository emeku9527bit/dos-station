typedef unsigned short u16;
typedef unsigned int u32;
static volatile u16 *const VGA = (u16 *)0xB8000;
static u32 cursor;
static void putc(char c, unsigned char attr) {
    /* Optional emulator debug console; no dependency on the port's presence. */
    __asm__ volatile ("outb %0, $0xe9" : : "a" ((unsigned char)c));
    if (c == '\n') { cursor = ((cursor / 80) + 1) * 80; return; }
    if (cursor < 80u * 25u) VGA[cursor++] = (u16)c | ((u16)attr << 8);
}
static void puts(const char *s) { while (*s) putc(*s++, 0x07); }
void kernel_main(void) {
    cursor = 0;
    puts("elf-dos 1.0.0 - kernel bring-up\n");
    puts("32-bit protected mode: OK\n");
    puts("Kernel entry: OK\n");
    puts("DOS ABI and filesystem: not initialized\n");
    for (;;) __asm__ volatile ("hlt");
}

