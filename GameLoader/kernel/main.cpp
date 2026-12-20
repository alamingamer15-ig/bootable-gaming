#include <stddef.h>
#include <stdint.h>
#include "ext2.hpp"

namespace {

constexpr uint16_t COM1             = 0x3F8;
constexpr uint32_t MULTIBOOT2_MAGIC = 0x36D76289U;

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void serial_init() {
    outb(COM1 + 1, 0x00); // Disable interrupts
    outb(COM1 + 3, 0x80); // Enable DLAB
    outb(COM1 + 0, 0x01); // Baud divisor low (115200)
    outb(COM1 + 1, 0x00); // Baud divisor high
    outb(COM1 + 3, 0x03); // 8N1
    outb(COM1 + 2, 0xC7); // Enable FIFO, clear, 14-byte threshold
    outb(COM1 + 4, 0x0B); // IRQs enabled, RTS/DSR set
}

static void serial_putc(char c) {
    uint32_t timeout = 100000U;
    while (!(inb(COM1 + 5) & 0x20)) {
        if (--timeout == 0) {
            return; // Avoid hanging forever if no UART is present.
        }
        __asm__ volatile("pause");
    }
    outb(COM1, uint8_t(c));
}

static void serial_write(const char* s) {
    while (*s) {
        if (*s == '\n') {
            serial_putc('\r');
        }
        serial_putc(*s++);
    }
}

[[noreturn]] static void halt() {
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}

} // namespace

extern "C" [[noreturn]] void kernel_main(uint32_t magic, uint32_t info) {
    serial_init();
    serial_write("\nGameLoader kernel entered.\n");
    serial_write("Boot protocol: Multiboot2\n");
    serial_write("Architecture: x86_64 long mode\n");

    if (magic != MULTIBOOT2_MAGIC) {
        serial_write("ERROR: invalid Multiboot2 boot magic.\n");
        halt();
    }

    (void)info;
    serial_write("Multiboot2 handoff validated.\n");
    serial_write("ATA PIO: probing primary master...\n");

    if (!ext2::mount()) {
        serial_write("EXT2_MOUNT_FAILED\n");
        halt();
    }
    serial_write("EXT2_MOUNT_OK\n");

    char test[64];
    size_t bytes = 0;
    if (!ext2::read_file("/boot/gameloader/ext2-test.txt", test, sizeof(test) - 1, &bytes)) {
        serial_write("EXT2_READ_FAILED\n");
        halt();
    }
    test[bytes] = '\0';

    const char expected[] = "GAMELOADER_EXT2_READ_OK";
    bool match = (bytes == sizeof(expected) - 1);
    for (size_t i = 0; i < bytes && match; ++i) {
        if (test[i] != expected[i]) {
            match = false;
        }
    }

    if (!match) {
        serial_write("EXT2_CONTENT_MISMATCH: got '");
        serial_write(test);
        serial_write("'\n");
        halt();
    }

    serial_write("EXT2_READ_OK\n");
    serial_write("GAMELOADER_KERNEL_OK\n");
    serial_write("GameLoader has control.\n");
    halt();
}