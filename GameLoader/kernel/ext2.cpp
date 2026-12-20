#include "ext2.hpp"

namespace {

constexpr uint16_t ATA_DATA    = 0x1F0;
constexpr uint16_t ATA_COUNT   = 0x1F2;
constexpr uint16_t ATA_LBA0    = 0x1F3;
constexpr uint16_t ATA_LBA1    = 0x1F4;
constexpr uint16_t ATA_LBA2    = 0x1F5;
constexpr uint16_t ATA_DRIVE   = 0x1F6;
constexpr uint16_t ATA_STATUS  = 0x1F7;
constexpr uint16_t ATA_COMMAND = 0x1F7;

constexpr uint32_t MAGIC          = 0xEF53;
constexpr uint32_t MAX_INODE_SIZE = 256;
constexpr uint32_t MAX_LBA28      = 0x10000000U;

static uint32_t part_lba         = 0;
static uint32_t block_size       = 0;
static uint32_t blocks_per_group = 0;
static uint32_t inodes_per_group = 0;
static uint32_t inode_size       = 128;
static uint32_t groups           = 0;
static uint32_t group_desc_block = 0;
static uint32_t first_data_block = 0;
static uint32_t total_blocks     = 0;
static uint32_t total_inodes     = 0;
static uint32_t first_ino        = 11;
static bool mounted              = false;

alignas(16) static uint8_t sector_buf[512];
alignas(16) static uint8_t block_buf[4096];
alignas(16) static uint8_t indirect_buf[4096];
alignas(16) static uint8_t bitmap_buf[4096];
alignas(16) static uint8_t gdt_buf[4096];
alignas(16) static uint8_t new_dir_buf[4096];
alignas(16) static uint8_t super_buf[1024];

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outw(uint16_t port, uint16_t value) {
    __asm__ volatile("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline uint16_t inw(uint16_t port) {
    uint16_t value;
    __asm__ volatile("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void serial_debug(const char* s) {
    while (*s) {
        uint32_t timeout = 100000;
        while (!(inb(0x3FD) & 0x20)) {
            if (--timeout == 0) {
                return; // Avoid hanging forever if no UART is present.
            }
            __asm__ volatile("pause");
        }
        outb(0x3F8, uint8_t(*s++));
    }
}

static uint16_t u16(const uint8_t* p) {
    return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

static uint32_t u32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
           (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

static void p16(uint8_t* p, uint16_t v) {
    p[0] = uint8_t(v);
    p[1] = uint8_t(v >> 8);
}

static void p32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v);
    p[1] = uint8_t(v >> 8);
    p[2] = uint8_t(v >> 16);
    p[3] = uint8_t(v >> 24);
}

static bool wait_ata(bool drq) {
    for (uint32_t i = 0; i < 1000000; ++i) {
        const uint8_t s = inb(ATA_STATUS);
        if (!s || (s & 0x80)) {
            continue;
        }
        if (s & 0x21) {
            return false;
        }
        if (!drq || (s & 0x08)) {
            return true;
        }
    }
    return false;
}

static void select_drive_lba(uint32_t lba) {
    outb(ATA_DRIVE, uint8_t(0xE0 | ((lba >> 24) & 0x0F)));
    for (uint32_t d = 0; d < 1000; ++d) {
        __asm__ volatile("pause");
    }
}

static bool read_sector(uint32_t lba, uint8_t* out) {
    if (lba >= MAX_LBA28) {
        return false;
    }
    if (!wait_ata(false)) {
        return false;
    }
    select_drive_lba(lba);
    if (!wait_ata(false)) {
        return false;
    }
    outb(ATA_COUNT, 1);
    outb(ATA_LBA0, uint8_t(lba));
    outb(ATA_LBA1, uint8_t(lba >> 8));
    outb(ATA_LBA2, uint8_t(lba >> 16));
    outb(ATA_COMMAND, 0x20);
    if (!wait_ata(true)) {
        return false;
    }
    for (uint32_t i = 0; i < 256; ++i) {
        const uint16_t w = inw(ATA_DATA);
        out[i * 2]     = uint8_t(w);
        out[i * 2 + 1] = uint8_t(w >> 8);
    }
    return wait_ata(false);
}

static bool write_sector(uint32_t lba, const uint8_t* in) {
    if (lba >= MAX_LBA28) {
        return false;
    }
    if (!wait_ata(false)) {
        return false;
    }
    select_drive_lba(lba);
    if (!wait_ata(false)) {
        return false;
    }
    outb(ATA_COUNT, 1);
    outb(ATA_LBA0, uint8_t(lba));
    outb(ATA_LBA1, uint8_t(lba >> 8));
    outb(ATA_LBA2, uint8_t(lba >> 16));
    outb(ATA_COMMAND, 0x30);
    if (!wait_ata(true)) {
        return false;
    }
    for (uint32_t i = 0; i < 256; ++i) {
        outw(ATA_DATA, uint16_t(in[i * 2]) | (uint16_t(in[i * 2 + 1]) << 8));
    }
    return wait_ata(false);
}

static bool disk_read(uint64_t off, void* dst, size_t len) {
    auto* out = static_cast<uint8_t*>(dst);
    while (len) {
        if (off / 512 >= MAX_LBA28 || !read_sector(uint32_t(off / 512), sector_buf)) {
            return false;
        }
        const uint32_t within = uint32_t(off % 512);
        size_t n = 512 - within;
        if (n > len) {
            n = len;
        }
        for (size_t i = 0; i < n; ++i) {
            out[i] = sector_buf[within + i];
        }
        out += n;
        off += n;
        len -= n;
    }
    return true;
}

static bool disk_write(uint64_t off, const void* src, size_t len) {
    const auto* in = static_cast<const uint8_t*>(src);
    uint8_t temp[512];
    while (len) {
        if (off / 512 >= MAX_LBA28) {
            return false;
        }
        const uint32_t lba    = uint32_t(off / 512);
        const uint32_t within = uint32_t(off % 512);
        size_t n = 512 - within;
        if (n > len) {
            n = len;
        }
        if (within || n != 512) {
            if (!read_sector(lba, sector_buf)) {
                return false;
            }
            for (uint32_t i = 0; i < 512; ++i) {
                temp[i] = sector_buf[i];
            }
        } else {
            for (uint32_t i = 0; i < 512; ++i) {
                temp[i] = in[i];
            }
        }
        for (size_t i = 0; i < n; ++i) {
            temp[within + i] = in[i];
        }
        if (!write_sector(lba, temp)) {
            return false;
        }
        in  += n;
        off += n;
        len -= n;
    }
    if (!wait_ata(false)) {
        return false;
    }
    select_drive_lba(0);
    if (!wait_ata(false)) {
        return false;
    }
    outb(ATA_COMMAND, 0xE7); // CACHE FLUSH
    return wait_ata(false);
}

static bool read_block(uint32_t b, uint8_t* out) {
    return b < total_blocks && block_size &&
           disk_read(uint64_t(part_lba) * 512 + uint64_t(b) * block_size, out, block_size);
}

static bool write_block(uint32_t b, const uint8_t* in) {
    return b < total_blocks && block_size &&
           disk_write(uint64_t(part_lba) * 512 + uint64_t(b) * block_size, in, block_size);
}

static uint64_t group_desc_offset(uint32_t group) {
    return uint64_t(group_desc_block) * block_size + uint64_t(group) * 32;
}

static bool read_group_desc(uint32_t group, uint8_t* out) {
    if (group >= groups) {
        return false;
    }
    return disk_read(uint64_t(part_lba) * 512 + group_desc_offset(group), out, 32);
}

static bool write_group_desc(uint32_t group, const uint8_t* in) {
    if (group >= groups) {
        return false;
    }
    return disk_write(uint64_t(part_lba) * 512 + group_desc_offset(group), in, 32);
}

static bool update_super_count(uint32_t offset, int32_t delta) {
    if (!disk_read(uint64_t(part_lba) * 512 + 1024, super_buf, sizeof(super_buf))) {
        return false;
    }
    uint32_t value = u32(super_buf + offset);
    if (delta < 0) {
        const uint32_t n = uint32_t(-delta);
        if (value < n) {
            return false;
        }
        value -= n;
    } else {
        value += uint32_t(delta);
    }
    p32(super_buf + offset, value);
    return disk_write(uint64_t(part_lba) * 512 + 1024, super_buf, sizeof(super_buf));
}

static bool allocate_block(uint32_t* out) {
    for (uint32_t g = 0; g < groups; ++g) {
        if (!read_group_desc(g, gdt_buf)) {
            return false;
        }
        if (!u16(gdt_buf + 12)) {
            continue;
        }
        const uint32_t bitmap = u32(gdt_buf);
        if (!bitmap || !read_block(bitmap, bitmap_buf)) {
            return false;
        }
        const uint32_t base = first_data_block + g * blocks_per_group;
        for (uint32_t bit = 0; bit < blocks_per_group && base + bit < total_blocks; ++bit) {
            const uint8_t mask = uint8_t(1U << (bit & 7));
            if (bitmap_buf[bit >> 3] & mask) {
                continue;
            }
            bitmap_buf[bit >> 3] |= mask;
            if (!write_block(bitmap, bitmap_buf)) {
                return false;
            }
            p16(gdt_buf + 12, uint16_t(u16(gdt_buf + 12) - 1));
            if (!write_group_desc(g, gdt_buf) || !update_super_count(12, -1)) {
                return false;
            }
            *out = base + bit;
            for (uint32_t i = 0; i < block_size; ++i) {
                block_buf[i] = 0;
            }
            return write_block(*out, block_buf);
        }
    }
    return false;
}

static bool free_block(uint32_t block) {
    if (block < first_data_block || block >= total_blocks) {
        return false;
    }
    const uint32_t rel = block - first_data_block;
    const uint32_t g   = rel / blocks_per_group;
    const uint32_t bit = rel % blocks_per_group;
    if (g >= groups || !read_group_desc(g, gdt_buf)) {
        return false;
    }
    const uint32_t bitmap = u32(gdt_buf);
    if (!bitmap || !read_block(bitmap, bitmap_buf)) {
        return false;
    }
    const uint8_t mask = uint8_t(1U << (bit & 7));
    if (!(bitmap_buf[bit >> 3] & mask)) {
        return false;
    }
    bitmap_buf[bit >> 3] &= uint8_t(~mask);
    if (!write_block(bitmap, bitmap_buf)) {
        return false;
    }
    p16(gdt_buf + 12, uint16_t(u16(gdt_buf + 12) + 1));
    return write_group_desc(g, gdt_buf) && update_super_count(12, 1);
}

static bool allocate_inode(uint32_t* out) {
    for (uint32_t g = 0; g < groups; ++g) {
        if (!read_group_desc(g, gdt_buf)) {
            return false;
        }
        if (!u16(gdt_buf + 14)) {
            continue;
        }
        const uint32_t bitmap = u32(gdt_buf + 4);
        if (!bitmap || !read_block(bitmap, bitmap_buf)) {
            return false;
        }
        for (uint32_t bit = 0; bit < inodes_per_group; ++bit) {
            const uint32_t ino = g * inodes_per_group + bit + 1;
            if (ino < first_ino || ino > total_inodes) {
                continue;
            }
            const uint8_t mask = uint8_t(1U << (bit & 7));
            if (bitmap_buf[bit >> 3] & mask) {
                continue;
            }
            bitmap_buf[bit >> 3] |= mask;
            if (!write_block(bitmap, bitmap_buf)) {
                return false;
            }
            p16(gdt_buf + 14, uint16_t(u16(gdt_buf + 14) - 1));
            if (!write_group_desc(g, gdt_buf) || !update_super_count(16, -1)) {
                return false;
            }
            *out = ino;
            return true;
        }
    }
    return false;
}

static bool free_inode(uint32_t ino) {
    if (!ino || ino > total_inodes || !inodes_per_group) {
        return false;
    }
    const uint32_t g   = (ino - 1) / inodes_per_group;
    const uint32_t bit = (ino - 1) % inodes_per_group;
    if (g >= groups || !read_group_desc(g, gdt_buf)) {
        return false;
    }
    const uint32_t bitmap = u32(gdt_buf + 4);
    if (!bitmap || !read_block(bitmap, bitmap_buf)) {
        return false;
    }
    const uint8_t mask = uint8_t(1U << (bit & 7));
    if (!(bitmap_buf[bit >> 3] & mask)) {
        return false;
    }
    bitmap_buf[bit >> 3] &= uint8_t(~mask);
    if (!write_block(bitmap, bitmap_buf)) {
        return false;
    }
    p16(gdt_buf + 14, uint16_t(u16(gdt_buf + 14) + 1));
    return write_group_desc(g, gdt_buf) && update_super_count(16, 1);
}

static bool read_inode(uint32_t ino, uint8_t* out) {
    if (!ino || ino > total_inodes || !inodes_per_group || inode_size > MAX_INODE_SIZE) {
        return false;
    }
    const uint32_t g   = (ino - 1) / inodes_per_group;
    const uint32_t idx = (ino - 1) % inodes_per_group;
    if (!read_group_desc(g, gdt_buf)) {
        return false;
    }
    const uint32_t table = u32(gdt_buf + 8);
    if (!table) {
        return false;
    }
    return disk_read(
        uint64_t(part_lba) * 512 + uint64_t(table) * block_size + uint64_t(idx) * inode_size,
        out,
        inode_size);
}

static bool write_inode(uint32_t ino, const uint8_t* in) {
    if (!ino || ino > total_inodes || !inodes_per_group || inode_size > MAX_INODE_SIZE) {
        return false;
    }
    const uint32_t g   = (ino - 1) / inodes_per_group;
    const uint32_t idx = (ino - 1) % inodes_per_group;
    if (!read_group_desc(g, gdt_buf)) {
        return false;
    }
    const uint32_t table = u32(gdt_buf + 8);
    if (!table) {
        return false;
    }
    return disk_write(
        uint64_t(part_lba) * 512 + uint64_t(table) * block_size + uint64_t(idx) * inode_size,
        in,
        inode_size);
}

static bool get_data_block(const uint8_t* ino, uint32_t logical, uint32_t* out) {
    if (logical < 12) {
        *out = u32(ino + 40 + logical * 4);
        return *out != 0;
    }
    logical -= 12;
    const uint32_t count = block_size / 4;
    if (logical >= count) {
        return false;
    }
    const uint32_t ind = u32(ino + 88);
    if (!ind || !read_block(ind, indirect_buf)) {
        return false;
    }
    *out = u32(indirect_buf + logical * 4);
    return *out != 0;
}

static bool inode_read(const uint8_t* ino, uint32_t off, uint8_t* out, size_t len) {
    while (len) {
        uint32_t b;
        if (!get_data_block(ino, off / block_size, &b) || !read_block(b, block_buf)) {
            return false;
        }
        const uint32_t within = off % block_size;
        size_t n = block_size - within;
        if (n > len) {
            n = len;
        }
        for (size_t i = 0; i < n; ++i) {
            out[i] = block_buf[within + i];
        }
        out += n;
        off += uint32_t(n);
        len -= n;
    }
    return true;
}

static bool ensure_data_block(uint8_t* ino, uint32_t logical, uint32_t* out) {
    if (logical < 12) {
        uint32_t b = u32(ino + 40 + logical * 4);
        if (!b) {
            if (!allocate_block(&b)) {
                return false;
            }
            p32(ino + 40 + logical * 4, b);
            p32(ino + 28, u32(ino + 28) + block_size / 512);
        }
        *out = b;
        return true;
    }
    logical -= 12;
    const uint32_t count = block_size / 4;
    if (logical >= count) {
        return false;
    }
    uint32_t ind = u32(ino + 88);
    if (!ind) {
        if (!allocate_block(&ind)) {
            return false;
        }
        p32(ino + 88, ind);
        p32(ino + 28, u32(ino + 28) + block_size / 512);
        for (uint32_t i = 0; i < block_size; ++i) {
            indirect_buf[i] = 0;
        }
    } else if (!read_block(ind, indirect_buf)) {
        return false;
    }
    uint32_t b = u32(indirect_buf + logical * 4);
    if (!b) {
        if (!allocate_block(&b)) {
            return false;
        }
        p32(indirect_buf + logical * 4, b);
        if (!write_block(ind, indirect_buf)) {
            free_block(b);
            return false;
        }
        p32(ino + 28, u32(ino + 28) + block_size / 512);
    }
    *out = b;
    return true;
}

static bool inode_write(uint8_t* ino, uint32_t off, const uint8_t* src, size_t len) {
    while (len) {
        uint32_t b;
        if (!ensure_data_block(ino, off / block_size, &b)) {
            return false;
        }
        const uint32_t within = off % block_size;
        size_t n = block_size - within;
        if (n > len) {
            n = len;
        }
        if (within || n != block_size) {
            if (!read_block(b, block_buf)) {
                return false;
            }
        } else {
            for (uint32_t i = 0; i < block_size; ++i) {
                block_buf[i] = 0;
            }
        }
        for (size_t i = 0; i < n; ++i) {
            block_buf[within + i] = src[i];
        }
        if (!write_block(b, block_buf)) {
            return false;
        }
        src += n;
        off += uint32_t(n);
        len -= n;
    }
    return true;
}

static bool truncate_inode(uint8_t* ino) {
    for (uint32_t i = 0; i < 12; ++i) {
        const uint32_t b = u32(ino + 40 + i * 4);
        if (b && !free_block(b)) {
            return false;
        }
        p32(ino + 40 + i * 4, 0);
    }
    const uint32_t ind = u32(ino + 88);
    if (ind) {
        if (!read_block(ind, indirect_buf)) {
            return false;
        }
        for (uint32_t i = 0; i < block_size / 4; ++i) {
            const uint32_t b = u32(indirect_buf + i * 4);
            if (b && !free_block(b)) {
                return false;
            }
        }
        if (!free_block(ind)) {
            return false;
        }
        p32(ino + 88, 0);
    }
    p32(ino + 28, 0);
    p32(ino + 4, 0);
    p32(ino + 108, 0);
    return true;
}

static bool lookup(uint32_t dir, const char* name, size_t n, uint32_t* out) {
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    alignas(16) uint8_t entry[272];
    if (!read_inode(dir, ino)) {
        return false;
    }
    const uint32_t size = u32(ino + 4);
    uint32_t off = 0;
    while (off + 8 <= size) {
        if (!inode_read(ino, off, entry, 8)) {
            return false;
        }
        const uint32_t child   = u32(entry);
        const uint16_t rec     = u16(entry + 4);
        const uint8_t  namelen = entry[6];
        if (rec < 8 || (rec & 3) || off + rec > size || namelen > rec - 8) {
            return false;
        }
        if (child && namelen == n) {
            if (!inode_read(ino, off + 8, entry + 8, namelen)) {
                return false;
            }
            bool same = true;
            for (size_t i = 0; i < n; ++i) {
                if (entry[8 + i] != uint8_t(name[i])) {
                    same = false;
                    break;
                }
            }
            if (same) {
                *out = child;
                return true;
            }
        }
        off += rec;
    }
    return false;
}

static bool resolve(const char* path, uint32_t* out) {
    if (!path || path[0] != '/') {
        return false;
    }
    uint32_t current = 2; // Root inode.
    size_t pos = 1;
    while (path[pos]) {
        while (path[pos] == '/') {
            ++pos;
        }
        if (!path[pos]) {
            break;
        }
        const size_t start = pos;
        while (path[pos] && path[pos] != '/') {
            ++pos;
        }
        const size_t n = pos - start;
        if (!n || n > 255 || !lookup(current, path + start, n, &current)) {
            return false;
        }
    }
    *out = current;
    return true;
}

static bool add_dir_entry(uint32_t parent, const char* name, size_t n, uint32_t child) {
    alignas(16) uint8_t dir[MAX_INODE_SIZE];
    alignas(16) uint8_t entry[272];
    if (!read_inode(parent, dir)) {
        return false;
    }
    const uint32_t size = u32(dir + 4);
    uint32_t off = 0;
    while (off < size) {
        if (!inode_read(dir, off, entry, 8)) {
            return false;
        }
        const uint16_t rec    = u16(entry + 4);
        const uint8_t  oldlen = entry[6];
        if (rec < 8 || (rec & 3) || off + rec > size || oldlen > rec - 8) {
            return false;
        }
        const uint16_t need = uint16_t((8 + n + 3) & ~size_t(3));
        if (!u32(entry) && rec >= need) {
            for (uint32_t i = 0; i < sizeof(entry); ++i) {
                entry[i] = 0;
            }
            p32(entry, child);
            p16(entry + 4, rec);
            entry[6] = uint8_t(n);
            entry[7] = 1;
            for (size_t i = 0; i < n; ++i) {
                entry[8 + i] = uint8_t(name[i]);
            }
            if (!inode_write(dir, off, entry, need)) {
                return false;
            }
            return write_inode(parent, dir);
        }
        const uint16_t used = uint16_t((8 + oldlen + 3) & ~3U);
        if (rec >= used + need) {
            p16(entry + 4, used);
            if (!inode_write(dir, off, entry, 8)) {
                return false;
            }
            for (uint32_t i = 0; i < sizeof(entry); ++i) {
                entry[i] = 0;
            }
            p32(entry, child);
            p16(entry + 4, uint16_t(rec - used));
            entry[6] = uint8_t(n);
            entry[7] = 1;
            for (size_t i = 0; i < n; ++i) {
                entry[8 + i] = uint8_t(name[i]);
            }
            if (!inode_write(dir, off + used, entry, need)) {
                return false;
            }
            return write_inode(parent, dir);
        }
        off += rec;
    }
    if (size % block_size) {
        return false;
    }
    const uint32_t logical = size / block_size;
    if (logical >= 12) {
        return false;
    }
    for (uint32_t i = 0; i < block_size; ++i) {
        new_dir_buf[i] = 0;
    }
    p32(new_dir_buf, child);
    p16(new_dir_buf + 4, uint16_t(block_size));
    new_dir_buf[6] = uint8_t(n);
    new_dir_buf[7] = 1;
    for (size_t i = 0; i < n; ++i) {
        new_dir_buf[8 + i] = uint8_t(name[i]);
    }
    if (!inode_write(dir, size, new_dir_buf, block_size)) {
        return false;
    }
    p32(dir + 4, size + block_size);
    return write_inode(parent, dir);
}

static bool split_parent(const char* path, char* parent, size_t parent_cap, const char** name, size_t* name_len) {
    if (!path || path[0] != '/' || !path[1]) {
        return false;
    }
    size_t len = 0;
    while (path[len]) {
        ++len;
    }
    size_t slash = len;
    while (slash && path[slash - 1] != '/') {
        --slash;
    }
    if (slash == len || len - slash == 0 || len - slash > 255) {
        return false;
    }
    *name     = path + slash;
    *name_len = len - slash;
    if (slash == 1) {
        if (parent_cap < 2) {
            return false;
        }
        parent[0] = '/';
        parent[1] = '\0';
    } else {
        const size_t pn = slash - 1;
        if (pn + 1 > parent_cap) {
            return false;
        }
        for (size_t i = 0; i < pn; ++i) {
            parent[i] = path[i];
        }
        parent[pn] = '\0';
    }
    return true;
}

static bool create_file(const char* path, uint32_t* out) {
    char parent_path[256];
    const char* name;
    size_t name_len;
    if (!split_parent(path, parent_path, sizeof(parent_path), &name, &name_len)) {
        return false;
    }
    uint32_t parent;
    if (!resolve(parent_path, &parent)) {
        return false;
    }
    alignas(16) uint8_t parent_ino[MAX_INODE_SIZE];
    if (!read_inode(parent, parent_ino) || (u16(parent_ino) & 0xF000) != 0x4000) {
        return false;
    }
    uint32_t ino_num;
    if (!allocate_inode(&ino_num)) {
        return false;
    }
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    for (uint32_t i = 0; i < inode_size; ++i) {
        ino[i] = 0;
    }
    p16(ino, 0x81A4);
    p16(ino + 26, 1);
    p32(ino + 100, 0);
    if (!write_inode(ino_num, ino) || !add_dir_entry(parent, name, name_len, ino_num)) {
        free_inode(ino_num);
        return false;
    }
    *out = ino_num;
    return true;
}

} // namespace

namespace ext2 {

bool mount() {
    mounted = false;
    serial_debug("EXT2_MOUNT_BEGIN\n");

    uint8_t mbr[512];
    if (!read_sector(0, mbr)) {
        serial_debug("EXT2_MBR_READ_FAIL\n");
        return false;
    }
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) {
        serial_debug("EXT2_MBR_SIG_FAIL\n");
        return false;
    }

    part_lba = 0;
    for (uint32_t i = 0; i < 4; ++i) {
        const uint8_t* e = mbr + 446 + i * 16;
        if (e[4] == 0x83) {
            part_lba = u32(e + 8);
            break;
        }
    }
    if (!part_lba) {
        serial_debug("EXT2_PARTITION_FAIL\n");
        return false;
    }

    if (!disk_read(uint64_t(part_lba) * 512 + 1024, super_buf, sizeof(super_buf))) {
        serial_debug("EXT2_SB_READ_FAIL\n");
        return false;
    }
    if (u16(super_buf + 56) != MAGIC) {
        serial_debug("EXT2_MAGIC_FAIL\n");
        return false;
    }

    const uint32_t revision = u32(super_buf + 76);
    const uint32_t log      = u32(super_buf + 24);
    if (log == 0) {
        block_size = 1024U;
    } else if (log == 1) {
        block_size = 2048U;
    } else if (log == 2) {
        block_size = 4096U;
    } else {
        serial_debug("EXT2_BLOCKSIZE_FAIL\n");
        return false;
    }

    total_inodes     = u32(super_buf + 0);
    total_blocks     = u32(super_buf + 4);
    first_data_block = u32(super_buf + 20);
    blocks_per_group = u32(super_buf + 32);
    inodes_per_group = u32(super_buf + 40);

    if (revision == 0) {
        inode_size = 128;
        first_ino  = 11;
    } else {
        inode_size = u16(super_buf + 88);
        first_ino  = u32(super_buf + 84);
    }

    if (!total_blocks || !total_inodes || !blocks_per_group || !inodes_per_group) {
        serial_debug("EXT2_COUNTS_INVALID\n");
        return false;
    }
    if (inode_size < 128 || (inode_size & (inode_size - 1)) ||
        inode_size > block_size || inode_size > MAX_INODE_SIZE) {
        serial_debug("EXT2_INODE_SIZE_INVALID\n");
        return false;
    }
    if (blocks_per_group > block_size * 8U) {
        serial_debug("EXT2_BPG_INVALID\n");
        return false;
    }
    if (inodes_per_group > block_size * 8U) {
        serial_debug("EXT2_IPG_INVALID\n");
        return false;
    }
    if (total_blocks <= first_data_block) {
        serial_debug("EXT2_TOTAL_BLOCKS_INVALID\n");
        return false;
    }

    groups           = ((total_blocks - first_data_block - 1) / blocks_per_group) + 1;
    group_desc_block = first_data_block + 1;
    mounted          = true;
    serial_debug("EXT2_MOUNT_DONE\n");
    return true;
}

bool read_file(const char* path, void* dst, size_t cap, size_t* done) {
    if (done) {
        *done = 0;
    }
    if (!mounted || !path || !dst) {
        return false;
    }
    uint32_t number;
    if (!resolve(path, &number)) {
        return false;
    }
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    if (!read_inode(number, ino) || (u16(ino) & 0xF000) != 0x8000) {
        return false;
    }
    const uint32_t size = u32(ino + 4);
    if (size > cap) {
        return false;
    }
    if (size && !inode_read(ino, 0, static_cast<uint8_t*>(dst), size)) {
        return false;
    }
    if (done) {
        *done = size;
    }
    return true;
}

bool write_file(const char* path, const void* src, size_t size) {
    if (!mounted || !path || (!src && size) || size > 0xFFFFFFFFU) {
        return false;
    }
    uint32_t number;
    if (!resolve(path, &number)) {
        if (!create_file(path, &number)) {
            return false;
        }
    }
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    if (!read_inode(number, ino) || (u16(ino) & 0xF000) != 0x8000) {
        return false;
    }
    if (!truncate_inode(ino)) {
        write_inode(number, ino);
        return false;
    }
    if (size && !inode_write(ino, 0, static_cast<const uint8_t*>(src), size)) {
        // Persist ino so any already-freed or newly allocated blocks stay in sync.
        p32(ino + 4, 0);
        write_inode(number, ino);
        return false;
    }
    p32(ino + 4, uint32_t(size));
    return write_inode(number, ino);
}

bool append_file(const char* path, const void* src, size_t size) {
    if (!mounted || !path || (!src && size) || size > 0xFFFFFFFFU) {
        return false;
    }
    uint32_t number;
    if (!resolve(path, &number)) {
        return false;
    }
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    if (!read_inode(number, ino) || (u16(ino) & 0xF000) != 0x8000) {
        return false;
    }
    const uint32_t old = u32(ino + 4);
    if (size > 0xFFFFFFFFU - old) {
        return false;
    }
    if (size && !inode_write(ino, old, static_cast<const uint8_t*>(src), size)) {
        // Persist ino so any newly allocated block pointers aren't leaked.
        write_inode(number, ino);
        return false;
    }
    p32(ino + 4, old + uint32_t(size));
    return write_inode(number, ino);
}

} // namespace ext2