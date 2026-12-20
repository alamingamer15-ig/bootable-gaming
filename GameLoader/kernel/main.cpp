#include <stdint.h>

namespace {
constexpr uint16_t COM1 = 0x3F8;

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

void serial_init() {
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x01);
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x0B);
}

void serial_putc(char value) {
    while ((inb(COM1 + 5) & 0x20) == 0) {
        __asm__ volatile ("pause");
    }
    outb(COM1, static_cast<uint8_t>(value));
}

void serial_write(const char* text) {
    while (*text != '\0') {
        if (*text == '\n') {
            serial_putc('\r');
        }
        serial_putc(*text++);
    }
}

void serial_hex(uint32_t value) {
    static constexpr char digits[] = "0123456789ABCDEF";
    serial_write("0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        serial_putc(digits[(value >> shift) & 0xF]);
    }
}
}

extern "C" [[noreturn]] void kernel_main(uint32_t boot_magic, uint32_t boot_info) {
    serial_init();
    serial_write("\nGameLoader kernel entered.\n");
    serial_write("Boot protocol: Multiboot2\n");
    serial_write("Architecture: x86_64 long mode\n");
    serial_write("Multiboot2 magic: ");
    serial_hex(boot_magic);
    serial_write("\nMultiboot2 info: ");
    serial_hex(boot_info);
    serial_write("\n");

    if (boot_magic != 0x36D76289) {
        serial_write("ERROR: invalid Multiboot2 boot magic.\n");
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }

    serial_write("GAMELOADER_KERNEL_OK\n");
    serial_write("GameLoader has control.\n");

    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}
