#include <stdint.h>
#include "ext2.hpp"

namespace {
constexpr uint16_t COM1 = 0x3F8;
static inline void outb(uint16_t p, uint8_t v) { __asm__ volatile("outb %0,%1" : : "a"(v), "Nd"(p)); }
static inline uint8_t inb(uint16_t p) { uint8_t v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
void serial_init() {
    outb(COM1 + 1, 0); outb(COM1 + 3, 0x80); outb(COM1, 1); outb(COM1 + 1, 0);
    outb(COM1 + 3, 3); outb(COM1 + 2, 0xC7); outb(COM1 + 4, 0x0B);
}
void serial_putc(char c) {
    while (!(inb(COM1 + 5) & 0x20)) __asm__ volatile("pause");
    outb(COM1, static_cast<uint8_t>(c));
}
void serial_write(const char* s) {
    while (*s) { if (*s == '\n') serial_putc('\r'); serial_putc(*s++); }
}
[[noreturn]] void halt() { for (;;) __asm__ volatile("cli; hlt"); }
}
extern "C" [[noreturn]] void kernel_main(uint32_t magic, uint32_t info) {
    serial_init();
    serial_write("\nGameLoader kernel entered.\n");
    serial_write("Boot protocol: Multiboot2\nArchitecture: x86_64 long mode\n");
    if (magic != 0x36D76289) { serial_write("ERROR: invalid Multiboot2 boot magic.\n"); halt(); }
    (void)info;
    serial_write("Multiboot2 handoff validated.\nATA PIO: probing primary master...\n");
    if (!ext2::mount()) { serial_write("EXT2_MOUNT_FAILED\n"); halt(); }
    serial_write("EXT2_MOUNT_OK\n");
    char test[64]; size_t bytes = 0;
    if (!ext2::read_file("/boot/gameloader/ext2-test.txt", test, sizeof(test) - 1, &bytes)) {
        serial_write("EXT2_READ_FAILED\n"); halt();
    }
    test[bytes] = '\0';
    const char expected[] = "GAMELOADER_EXT2_READ_OK";
    bool match = bytes == sizeof(expected) - 1;
    for (size_t i = 0; i < bytes && match; ++i) if (test[i] != expected[i]) match = false;
    if (!match) { serial_write("EXT2_CONTENT_MISMATCH\n"); halt(); }
    serial_write("EXT2_READ_OK\nGAMELOADER_KERNEL_OK\nGameLoader has control.\n");
    halt();
}
