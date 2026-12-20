#include "ext2.hpp"

namespace {

// ---------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------

constexpr uint16_t ATA_DATA       = 0x1F0;
constexpr uint16_t ATA_COUNT      = 0x1F2;
constexpr uint16_t ATA_LBA0       = 0x1F3;
constexpr uint16_t ATA_LBA1       = 0x1F4;
constexpr uint16_t ATA_LBA2       = 0x1F5;
constexpr uint16_t ATA_DRIVE      = 0x1F6;
constexpr uint16_t ATA_STATUS     = 0x1F7;
constexpr uint16_t ATA_COMMAND    = 0x1F7;

constexpr uint8_t ATA_CMD_READ    = 0x20;
constexpr uint8_t ATA_CMD_WRITE   = 0x30;
constexpr uint8_t ATA_CMD_FLUSH   = 0xE7;
constexpr uint8_t ATA_SR_ERR      = 0x01;
constexpr uint8_t ATA_SR_DRQ      = 0x08;
constexpr uint8_t ATA_SR_DF       = 0x20;
constexpr uint8_t ATA_SR_BSY      = 0x80;

constexpr uint32_t MAX_LBA28      = 0x10000000U;
constexpr uint32_t EXT2_MAGIC     = 0xEF53U;
constexpr uint32_t ROOT_INODE     = 2U;
constexpr uint32_t MAX_INODE_SIZE = 256U;
constexpr uint32_t MAX_BLOCK_SIZE = 4096U;
constexpr uint32_t MAX_NAME_LEN   = 255U;

constexpr uint16_t MODE_TYPE_MASK = 0xF000U;
constexpr uint16_t MODE_DIR       = 0x4000U;
constexpr uint16_t MODE_REG       = 0x8000U;
constexpr uint16_t MODE_SYMLINK   = 0xA000U;

constexpr uint8_t  FT_UNKNOWN     = 0;
constexpr uint8_t  FT_REG_FILE    = 1;
constexpr uint8_t  FT_DIR         = 2;

// ---------------------------------------------------------------------------
// Driver state (freestanding, zero heap usage)
// ---------------------------------------------------------------------------

static uint32_t g_part_lba         = 0;
static uint32_t g_block_size       = 0;
static uint32_t g_blocks_per_group = 0;
static uint32_t g_inodes_per_group = 0;
static uint32_t g_inode_size       = 128;
static uint32_t g_groups           = 0;
static uint32_t g_group_desc_block = 0;
static uint32_t g_first_data_block = 0;
static uint32_t g_total_blocks     = 0;
static uint32_t g_total_inodes     = 0;
static uint32_t g_first_ino        = 11;
static bool     g_mounted          = false;

alignas(16) static uint8_t g_sector_buf[512];
alignas(16) static uint8_t g_block_buf[MAX_BLOCK_SIZE];
alignas(16) static uint8_t g_indirect_buf[MAX_BLOCK_SIZE];
alignas(16) static uint8_t g_dindirect_buf[MAX_BLOCK_SIZE];
alignas(16) static uint8_t g_bitmap_buf[MAX_BLOCK_SIZE];
alignas(16) static uint8_t g_zero_buf[MAX_BLOCK_SIZE];
alignas(16) static uint8_t g_gdt_buf[32];
alignas(16) static uint8_t g_super_buf[1024];

// ---------------------------------------------------------------------------
// Low-level helpers (no libc dependency)
// ---------------------------------------------------------------------------

static void zero_mem(void* dst, size_t len) {
    auto* p = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < len; ++i) {
        p[i] = 0;
    }
}

static void copy_mem(void* dst, const void* src, size_t len) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < len; ++i) {
        d[i] = s[i];
    }
}

static size_t str_len(const char* s) {
    size_t n = 0;
    while (s[n]) {
        ++n;
    }
    return n;
}

static bool bytes_eq(const char* a, const char* b, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

static uint16_t read_u16(const uint8_t* p) {
    return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

static uint32_t read_u32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
           (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

static void write_u16(uint8_t* p, uint16_t v) {
    p[0] = uint8_t(v);
    p[1] = uint8_t(v >> 8);
}

static void write_u32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v);
    p[1] = uint8_t(v >> 8);
    p[2] = uint8_t(v >> 16);
    p[3] = uint8_t(v >> 24);
}

static ext2::FileType mode_to_file_type(uint16_t mode) {
    const uint16_t t = uint16_t(mode & MODE_TYPE_MASK);
    if (t == MODE_REG)     return ext2::FileType::Regular;
    if (t == MODE_DIR)     return ext2::FileType::Directory;
    if (t == MODE_SYMLINK) return ext2::FileType::Symlink;
    return ext2::FileType::Other;
}

static ext2::FileType dir_ft_to_file_type(uint8_t ft, uint32_t ino_num);

// ---------------------------------------------------------------------------
// x86 ATA PIO driver (primary master, LBA28)
// ---------------------------------------------------------------------------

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

static bool ata_wait(bool wait_drq) {
    for (uint32_t i = 0; i < 1000000U; ++i) {
        const uint8_t s = inb(ATA_STATUS);
        if (!s || (s & ATA_SR_BSY)) {
            continue;
        }
        if (s & (ATA_SR_ERR | ATA_SR_DF)) {
            return false;
        }
        if (!wait_drq || (s & ATA_SR_DRQ)) {
            return true;
        }
    }
    return false;
}

static void ata_select_lba(uint32_t lba) {
    outb(ATA_DRIVE, uint8_t(0xE0U | ((lba >> 24) & 0x0FU)));
    for (uint32_t d = 0; d < 1000U; ++d) {
        __asm__ volatile("pause");
    }
}

static bool ata_read_sector(uint32_t lba, uint8_t* out) {
    if (lba >= MAX_LBA28 || !ata_wait(false)) {
        return false;
    }
    ata_select_lba(lba);
    if (!ata_wait(false)) {
        return false;
    }
    outb(ATA_COUNT, 1);
    outb(ATA_LBA0, uint8_t(lba));
    outb(ATA_LBA1, uint8_t(lba >> 8));
    outb(ATA_LBA2, uint8_t(lba >> 16));
    outb(ATA_COMMAND, ATA_CMD_READ);
    if (!ata_wait(true)) {
        return false;
    }
    for (uint32_t i = 0; i < 256U; ++i) {
        const uint16_t w = inw(ATA_DATA);
        out[i * 2]     = uint8_t(w);
        out[i * 2 + 1] = uint8_t(w >> 8);
    }
    return ata_wait(false);
}

static bool ata_write_sector(uint32_t lba, const uint8_t* in) {
    if (lba >= MAX_LBA28 || !ata_wait(false)) {
        return false;
    }
    ata_select_lba(lba);
    if (!ata_wait(false)) {
        return false;
    }
    outb(ATA_COUNT, 1);
    outb(ATA_LBA0, uint8_t(lba));
    outb(ATA_LBA1, uint8_t(lba >> 8));
    outb(ATA_LBA2, uint8_t(lba >> 16));
    outb(ATA_COMMAND, ATA_CMD_WRITE);
    if (!ata_wait(true)) {
        return false;
    }
    for (uint32_t i = 0; i < 256U; ++i) {
        outw(ATA_DATA, uint16_t(in[i * 2]) | (uint16_t(in[i * 2 + 1]) << 8));
    }
    return ata_wait(false);
}

static bool ata_flush() {
    if (!ata_wait(false)) {
        return false;
    }
    ata_select_lba(0);
    if (!ata_wait(false)) {
        return false;
    }
    outb(ATA_COMMAND, ATA_CMD_FLUSH);
    return ata_wait(false);
}

static bool disk_read(uint64_t off, void* dst, size_t len) {
    auto* out = static_cast<uint8_t*>(dst);
    while (len) {
        const uint64_t lba64 = off / 512ULL;
        if (lba64 >= MAX_LBA28 || !ata_read_sector(uint32_t(lba64), g_sector_buf)) {
            return false;
        }
        const uint32_t within = uint32_t(off % 512ULL);
        size_t n = 512U - within;
        if (n > len) {
            n = len;
        }
        copy_mem(out, g_sector_buf + within, n);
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
        const uint64_t lba64 = off / 512ULL;
        if (lba64 >= MAX_LBA28) {
            return false;
        }
        const uint32_t lba    = uint32_t(lba64);
        const uint32_t within = uint32_t(off % 512ULL);
        size_t n = 512U - within;
        if (n > len) {
            n = len;
        }
        if (within || n != 512U) {
            if (!ata_read_sector(lba, temp)) {
                return false;
            }
        }
        copy_mem(temp + within, in, n);
        if (!ata_write_sector(lba, temp)) {
            return false;
        }
        in  += n;
        off += n;
        len -= n;
    }
    return ata_flush();
}

// ---------------------------------------------------------------------------
// Block, superblock, and group descriptor helpers
// ---------------------------------------------------------------------------

static bool read_block(uint32_t block, uint8_t* out) {
    if (!g_block_size || block >= g_total_blocks) {
        return false;
    }
    return disk_read(uint64_t(g_part_lba) * 512ULL + uint64_t(block) * g_block_size, out, g_block_size);
}

static bool write_block(uint32_t block, const uint8_t* in) {
    if (!g_block_size || block >= g_total_blocks) {
        return false;
    }
    return disk_write(uint64_t(g_part_lba) * 512ULL + uint64_t(block) * g_block_size, in, g_block_size);
}

static uint64_t group_desc_byte_offset(uint32_t group) {
    return uint64_t(g_part_lba) * 512ULL +
           uint64_t(g_group_desc_block) * g_block_size +
           uint64_t(group) * 32ULL;
}

static bool read_group_desc(uint32_t group, uint8_t* out) {
    if (group >= g_groups) {
        return false;
    }
    return disk_read(group_desc_byte_offset(group), out, 32);
}

static bool write_group_desc(uint32_t group, const uint8_t* in) {
    if (group >= g_groups) {
        return false;
    }
    return disk_write(group_desc_byte_offset(group), in, 32);
}

static bool update_super_count(uint32_t offset, int32_t delta) {
    const uint64_t sb_off = uint64_t(g_part_lba) * 512ULL + 1024ULL;
    if (!disk_read(sb_off, g_super_buf, sizeof(g_super_buf))) {
        return false;
    }
    uint32_t value = read_u32(g_super_buf + offset);
    if (delta < 0) {
        const uint32_t n = uint32_t(-delta);
        if (value < n) {
            return false;
        }
        value -= n;
    } else {
        value += uint32_t(delta);
    }
    write_u32(g_super_buf + offset, value);
    return disk_write(sb_off, g_super_buf, sizeof(g_super_buf));
}

// ---------------------------------------------------------------------------
// Block & inode allocation / freeing
// ---------------------------------------------------------------------------

static bool allocate_block(uint32_t* out) {
    for (uint32_t g = 0; g < g_groups; ++g) {
        if (!read_group_desc(g, g_gdt_buf)) {
            return false;
        }
        const uint16_t free_cnt = read_u16(g_gdt_buf + 12);
        if (!free_cnt) {
            continue;
        }
        const uint32_t bitmap = read_u32(g_gdt_buf + 0);
        if (!bitmap || !read_block(bitmap, g_bitmap_buf)) {
            return false;
        }
        const uint32_t base = g_first_data_block + g * g_blocks_per_group;
        for (uint32_t bit = 0; bit < g_blocks_per_group && base + bit < g_total_blocks; ++bit) {
            const uint8_t mask = uint8_t(1U << (bit & 7U));
            if (g_bitmap_buf[bit >> 3] & mask) {
                continue;
            }
            g_bitmap_buf[bit >> 3] |= mask;
            if (!write_block(bitmap, g_bitmap_buf)) {
                return false;
            }
            write_u16(g_gdt_buf + 12, uint16_t(free_cnt - 1));
            if (!write_group_desc(g, g_gdt_buf) || !update_super_count(12, -1)) {
                return false;
            }
            const uint32_t blk = base + bit;
            if (!write_block(blk, g_zero_buf)) {
                return false;
            }
            *out = blk;
            return true;
        }
    }
    return false;
}

static bool free_block(uint32_t block) {
    if (block < g_first_data_block || block >= g_total_blocks) {
        return false;
    }
    const uint32_t rel = block - g_first_data_block;
    const uint32_t g   = rel / g_blocks_per_group;
    const uint32_t bit = rel % g_blocks_per_group;
    if (g >= g_groups || !read_group_desc(g, g_gdt_buf)) {
        return false;
    }
    const uint32_t bitmap = read_u32(g_gdt_buf + 0);
    if (!bitmap || !read_block(bitmap, g_bitmap_buf)) {
        return false;
    }
    const uint8_t mask = uint8_t(1U << (bit & 7U));
    if (!(g_bitmap_buf[bit >> 3] & mask)) {
        return false;
    }
    g_bitmap_buf[bit >> 3] &= uint8_t(~mask);
    if (!write_block(bitmap, g_bitmap_buf)) {
        return false;
    }
    write_u16(g_gdt_buf + 12, uint16_t(read_u16(g_gdt_buf + 12) + 1));
    return write_group_desc(g, g_gdt_buf) && update_super_count(12, 1);
}

static bool allocate_inode(bool is_dir, uint32_t* out) {
    for (uint32_t g = 0; g < g_groups; ++g) {
        if (!read_group_desc(g, g_gdt_buf)) {
            return false;
        }
        const uint16_t free_cnt = read_u16(g_gdt_buf + 14);
        if (!free_cnt) {
            continue;
        }
        const uint32_t bitmap = read_u32(g_gdt_buf + 4);
        if (!bitmap || !read_block(bitmap, g_bitmap_buf)) {
            return false;
        }
        for (uint32_t bit = 0; bit < g_inodes_per_group; ++bit) {
            const uint32_t ino = g * g_inodes_per_group + bit + 1;
            if (ino < g_first_ino || ino > g_total_inodes) {
                continue;
            }
            const uint8_t mask = uint8_t(1U << (bit & 7U));
            if (g_bitmap_buf[bit >> 3] & mask) {
                continue;
            }
            g_bitmap_buf[bit >> 3] |= mask;
            if (!write_block(bitmap, g_bitmap_buf)) {
                return false;
            }
            write_u16(g_gdt_buf + 14, uint16_t(free_cnt - 1));
            if (is_dir) {
                write_u16(g_gdt_buf + 16, uint16_t(read_u16(g_gdt_buf + 16) + 1));
            }
            if (!write_group_desc(g, g_gdt_buf) || !update_super_count(16, -1)) {
                return false;
            }
            *out = ino;
            return true;
        }
    }
    return false;
}

static bool free_inode(uint32_t ino, bool is_dir) {
    if (!ino || ino > g_total_inodes || !g_inodes_per_group) {
        return false;
    }
    const uint32_t g   = (ino - 1) / g_inodes_per_group;
    const uint32_t bit = (ino - 1) % g_inodes_per_group;
    if (g >= g_groups || !read_group_desc(g, g_gdt_buf)) {
        return false;
    }
    const uint32_t bitmap = read_u32(g_gdt_buf + 4);
    if (!bitmap || !read_block(bitmap, g_bitmap_buf)) {
        return false;
    }
    const uint8_t mask = uint8_t(1U << (bit & 7U));
    if (!(g_bitmap_buf[bit >> 3] & mask)) {
        return false;
    }
    g_bitmap_buf[bit >> 3] &= uint8_t(~mask);
    if (!write_block(bitmap, g_bitmap_buf)) {
        return false;
    }
    write_u16(g_gdt_buf + 14, uint16_t(read_u16(g_gdt_buf + 14) + 1));
    if (is_dir) {
        const uint16_t dirs = read_u16(g_gdt_buf + 16);
        if (dirs > 0) {
            write_u16(g_gdt_buf + 16, uint16_t(dirs - 1));
        }
    }
    return write_group_desc(g, g_gdt_buf) && update_super_count(16, 1);
}

// ---------------------------------------------------------------------------
// Inode read/write & block mapping (direct + single + double indirect)
// ---------------------------------------------------------------------------

static bool read_inode(uint32_t ino, uint8_t* out) {
    if (!ino || ino > g_total_inodes || !g_inodes_per_group || g_inode_size > MAX_INODE_SIZE) {
        return false;
    }
    const uint32_t g   = (ino - 1) / g_inodes_per_group;
    const uint32_t idx = (ino - 1) % g_inodes_per_group;
    if (!read_group_desc(g, g_gdt_buf)) {
        return false;
    }
    const uint32_t table = read_u32(g_gdt_buf + 8);
    if (!table) {
        return false;
    }
    const uint64_t off = uint64_t(g_part_lba) * 512ULL +
                         uint64_t(table) * g_block_size +
                         uint64_t(idx) * g_inode_size;
    return disk_read(off, out, g_inode_size);
}

static bool write_inode(uint32_t ino, const uint8_t* in) {
    if (!ino || ino > g_total_inodes || !g_inodes_per_group || g_inode_size > MAX_INODE_SIZE) {
        return false;
    }
    const uint32_t g   = (ino - 1) / g_inodes_per_group;
    const uint32_t idx = (ino - 1) % g_inodes_per_group;
    if (!read_group_desc(g, g_gdt_buf)) {
        return false;
    }
    const uint32_t table = read_u32(g_gdt_buf + 8);
    if (!table) {
        return false;
    }
    const uint64_t off = uint64_t(g_part_lba) * 512ULL +
                         uint64_t(table) * g_block_size +
                         uint64_t(idx) * g_inode_size;
    return disk_write(off, in, g_inode_size);
}

static ext2::FileType dir_ft_to_file_type(uint8_t ft, uint32_t ino_num) {
    if (ft == 1) return ext2::FileType::Regular;
    if (ft == 2) return ext2::FileType::Directory;
    if (ft == 7) return ext2::FileType::Symlink;
    if (ft != 0) return ext2::FileType::Other;
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    if (!read_inode(ino_num, ino)) {
        return ext2::FileType::Unknown;
    }
    return mode_to_file_type(read_u16(ino));
}

static bool get_data_block(const uint8_t* ino, uint32_t logical, uint32_t* out) {
    const uint32_t ptrs = g_block_size / 4U;

    // Direct blocks [0..11]
    if (logical < 12U) {
        *out = read_u32(ino + 40 + logical * 4U);
        return *out != 0;
    }
    logical -= 12U;

    // Single indirect [0..ptrs-1]
    if (logical < ptrs) {
        const uint32_t ind = read_u32(ino + 88);
        if (!ind || !read_block(ind, g_indirect_buf)) {
            return false;
        }
        *out = read_u32(g_indirect_buf + logical * 4U);
        return *out != 0;
    }
    logical -= ptrs;

    // Double indirect [0..ptrs*ptrs-1]
    const uint64_t dbl_cap = uint64_t(ptrs) * uint64_t(ptrs);
    if (uint64_t(logical) >= dbl_cap) {
        return false;
    }
    const uint32_t dind = read_u32(ino + 92);
    if (!dind || !read_block(dind, g_dindirect_buf)) {
        return false;
    }
    const uint32_t l1  = logical / ptrs;
    const uint32_t l2  = logical % ptrs;
    const uint32_t ind = read_u32(g_dindirect_buf + l1 * 4U);
    if (!ind || !read_block(ind, g_indirect_buf)) {
        return false;
    }
    *out = read_u32(g_indirect_buf + l2 * 4U);
    return *out != 0;
}

static bool ensure_data_block(uint8_t* ino, uint32_t logical, uint32_t* out) {
    const uint32_t ptrs     = g_block_size / 4U;
    const uint32_t blk_sect = g_block_size / 512U;

    // Direct blocks
    if (logical < 12U) {
        uint32_t b = read_u32(ino + 40 + logical * 4U);
        if (!b) {
            if (!allocate_block(&b)) {
                return false;
            }
            write_u32(ino + 40 + logical * 4U, b);
            write_u32(ino + 28, read_u32(ino + 28) + blk_sect);
        }
        *out = b;
        return true;
    }
    logical -= 12U;

    // Single indirect
    if (logical < ptrs) {
        uint32_t ind = read_u32(ino + 88);
        if (!ind) {
            if (!allocate_block(&ind)) {
                return false;
            }
            write_u32(ino + 88, ind);
            write_u32(ino + 28, read_u32(ino + 28) + blk_sect);
            zero_mem(g_indirect_buf, g_block_size);
        } else if (!read_block(ind, g_indirect_buf)) {
            return false;
        }
        uint32_t b = read_u32(g_indirect_buf + logical * 4U);
        if (!b) {
            if (!allocate_block(&b)) {
                return false;
            }
            write_u32(g_indirect_buf + logical * 4U, b);
            if (!write_block(ind, g_indirect_buf)) {
                free_block(b);
                return false;
            }
            write_u32(ino + 28, read_u32(ino + 28) + blk_sect);
        }
        *out = b;
        return true;
    }
    logical -= ptrs;

    // Double indirect
    const uint64_t dbl_cap = uint64_t(ptrs) * uint64_t(ptrs);
    if (uint64_t(logical) >= dbl_cap) {
        return false;
    }
    uint32_t dind = read_u32(ino + 92);
    if (!dind) {
        if (!allocate_block(&dind)) {
            return false;
        }
        write_u32(ino + 92, dind);
        write_u32(ino + 28, read_u32(ino + 28) + blk_sect);
        zero_mem(g_dindirect_buf, g_block_size);
    } else if (!read_block(dind, g_dindirect_buf)) {
        return false;
    }

    const uint32_t l1 = logical / ptrs;
    const uint32_t l2 = logical % ptrs;
    uint32_t ind = read_u32(g_dindirect_buf + l1 * 4U);
    if (!ind) {
        if (!allocate_block(&ind)) {
            return false;
        }
        write_u32(g_dindirect_buf + l1 * 4U, ind);
        if (!write_block(dind, g_dindirect_buf)) {
            free_block(ind);
            return false;
        }
        write_u32(ino + 28, read_u32(ino + 28) + blk_sect);
        zero_mem(g_indirect_buf, g_block_size);
    } else if (!read_block(ind, g_indirect_buf)) {
        return false;
    }

    uint32_t b = read_u32(g_indirect_buf + l2 * 4U);
    if (!b) {
        if (!allocate_block(&b)) {
            return false;
        }
        write_u32(g_indirect_buf + l2 * 4U, b);
        if (!write_block(ind, g_indirect_buf)) {
            free_block(b);
            return false;
        }
        write_u32(ino + 28, read_u32(ino + 28) + blk_sect);
    }
    *out = b;
    return true;
}

static bool inode_read(const uint8_t* ino, uint32_t off, uint8_t* out, size_t len) {
    while (len) {
        uint32_t b;
        if (!get_data_block(ino, off / g_block_size, &b) || !read_block(b, g_block_buf)) {
            return false;
        }
        const uint32_t within = off % g_block_size;
        size_t n = g_block_size - within;
        if (n > len) {
            n = len;
        }
        copy_mem(out, g_block_buf + within, n);
        out += n;
        off += uint32_t(n);
        len -= n;
    }
    return true;
}

static bool inode_write(uint8_t* ino, uint32_t off, const uint8_t* src, size_t len) {
    while (len) {
        uint32_t b;
        if (!ensure_data_block(ino, off / g_block_size, &b)) {
            return false;
        }
        const uint32_t within = off % g_block_size;
        size_t n = g_block_size - within;
        if (n > len) {
            n = len;
        }
        if (within || n != g_block_size) {
            if (!read_block(b, g_block_buf)) {
                return false;
            }
        } else {
            zero_mem(g_block_buf, g_block_size);
        }
        copy_mem(g_block_buf + within, src, n);
        if (!write_block(b, g_block_buf)) {
            return false;
        }
        src += n;
        off += uint32_t(n);
        len -= n;
    }
    return true;
}

static bool free_indirect_tree(uint32_t ind_block) {
    if (!ind_block) {
        return true;
    }
    if (!read_block(ind_block, g_indirect_buf)) {
        return false;
    }
    const uint32_t ptrs = g_block_size / 4U;
    for (uint32_t i = 0; i < ptrs; ++i) {
        const uint32_t b = read_u32(g_indirect_buf + i * 4U);
        if (b && !free_block(b)) {
            return false;
        }
    }
    return free_block(ind_block);
}

static bool truncate_inode(uint8_t* ino) {
    // Direct blocks
    for (uint32_t i = 0; i < 12U; ++i) {
        const uint32_t b = read_u32(ino + 40 + i * 4U);
        if (b && !free_block(b)) {
            return false;
        }
        write_u32(ino + 40 + i * 4U, 0);
    }

    // Single indirect
    const uint32_t ind = read_u32(ino + 88);
    if (ind) {
        if (!free_indirect_tree(ind)) {
            return false;
        }
        write_u32(ino + 88, 0);
    }

    // Double indirect
    const uint32_t dind = read_u32(ino + 92);
    if (dind) {
        if (!read_block(dind, g_dindirect_buf)) {
            return false;
        }
        const uint32_t ptrs = g_block_size / 4U;
        for (uint32_t i = 0; i < ptrs; ++i) {
            const uint32_t l1 = read_u32(g_dindirect_buf + i * 4U);
            if (l1 && !free_indirect_tree(l1)) {
                return false;
            }
        }
        if (!free_block(dind)) {
            return false;
        }
        write_u32(ino + 92, 0);
    }

    write_u32(ino + 28, 0);   // i_blocks
    write_u32(ino + 4, 0);    // i_size
    write_u32(ino + 108, 0);  // i_size_high / i_dir_acl
    return true;
}

// ---------------------------------------------------------------------------
// Path & directory helpers
// ---------------------------------------------------------------------------

static bool lookup_entry(uint32_t dir_ino, const char* name, size_t name_len, uint32_t* out_ino) {
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    alignas(16) uint8_t entry[272];
    if (!read_inode(dir_ino, ino) || (read_u16(ino) & MODE_TYPE_MASK) != MODE_DIR) {
        return false;
    }
    const uint32_t size = read_u32(ino + 4);
    uint32_t off = 0;
    while (off + 8U <= size) {
        if (!inode_read(ino, off, entry, 8)) {
            return false;
        }
        const uint32_t child   = read_u32(entry);
        const uint16_t rec_len = read_u16(entry + 4);
        const uint8_t  ent_len = entry[6];
        if (rec_len < 8U || (rec_len & 3U) || off + rec_len > size || ent_len > rec_len - 8U) {
            return false;
        }
        if (child && ent_len == name_len) {
            if (!inode_read(ino, off + 8U, entry + 8, ent_len)) {
                return false;
            }
            if (bytes_eq(reinterpret_cast<const char*>(entry + 8), name, name_len)) {
                *out_ino = child;
                return true;
            }
        }
        off += rec_len;
    }
    return false;
}

static bool resolve_path(const char* path, uint32_t* out_ino) {
    if (!path || path[0] != '/') {
        return false;
    }
    uint32_t current = ROOT_INODE;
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
        if (!n || n > MAX_NAME_LEN || !lookup_entry(current, path + start, n, &current)) {
            return false;
        }
    }
    *out_ino = current;
    return true;
}

static bool split_parent(const char* path, char* parent, size_t parent_cap, const char** name, size_t* name_len) {
    if (!path || path[0] != '/') {
        return false;
    }
    size_t len = str_len(path);
    // Strip trailing slashes (but keep root "/").
    while (len > 1 && path[len - 1] == '/') {
        --len;
    }
    if (len <= 1) {
        return false; // Root has no parent.
    }
    size_t slash = len;
    while (slash && path[slash - 1] != '/') {
        --slash;
    }
    const size_t n = len - slash;
    if (!n || n > MAX_NAME_LEN) {
        return false;
    }
    *name     = path + slash;
    *name_len = n;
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
        copy_mem(parent, path, pn);
        parent[pn] = '\0';
    }
    return true;
}

static bool is_dot_or_dotdot(const char* name, size_t len) {
    return (len == 1 && name[0] == '.') ||
           (len == 2 && name[0] == '.' && name[1] == '.');
}

static bool is_dir_empty(uint32_t dir_ino) {
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    alignas(16) uint8_t entry[272];
    if (!read_inode(dir_ino, ino) || (read_u16(ino) & MODE_TYPE_MASK) != MODE_DIR) {
        return false;
    }
    const uint32_t size = read_u32(ino + 4);
    uint32_t off = 0;
    while (off + 8U <= size) {
        if (!inode_read(ino, off, entry, 8)) {
            return false;
        }
        const uint32_t child   = read_u32(entry);
        const uint16_t rec_len = read_u16(entry + 4);
        const uint8_t  ent_len = entry[6];
        if (rec_len < 8U || (rec_len & 3U) || off + rec_len > size || ent_len > rec_len - 8U) {
            return false;
        }
        if (child) {
            if (!inode_read(ino, off + 8U, entry + 8, ent_len)) {
                return false;
            }
            if (!is_dot_or_dotdot(reinterpret_cast<const char*>(entry + 8), ent_len)) {
                return false;
            }
        }
        off += rec_len;
    }
    return true;
}

static bool add_dir_entry(uint32_t parent_ino, const char* name, size_t n, uint32_t child, uint8_t file_type) {
    alignas(16) uint8_t dir[MAX_INODE_SIZE];
    alignas(16) uint8_t entry[272];
    if (!read_inode(parent_ino, dir) || (read_u16(dir) & MODE_TYPE_MASK) != MODE_DIR) {
        return false;
    }
    const uint32_t size = read_u32(dir + 4);
    const uint16_t need = uint16_t((8U + n + 3U) & ~size_t(3U));
    uint32_t off = 0;

    while (off + 8U <= size) {
        if (!inode_read(dir, off, entry, 8)) {
            return false;
        }
        const uint32_t existing_ino = read_u32(entry);
        const uint16_t rec_len      = read_u16(entry + 4);
        const uint8_t  old_len      = entry[6];
        if (rec_len < 8U || (rec_len & 3U) || off + rec_len > size || old_len > rec_len - 8U) {
            return false;
        }

        // Reuse a deleted entry slot.
        if (!existing_ino && rec_len >= need) {
            zero_mem(entry, need);
            write_u32(entry, child);
            write_u16(entry + 4, rec_len);
            entry[6] = uint8_t(n);
            entry[7] = file_type;
            copy_mem(entry + 8, name, n);
            if (!inode_write(dir, off, entry, need)) {
                return false;
            }
            return write_inode(parent_ino, dir);
        }

        // Split trailing free space from an active entry.
        const uint16_t used = uint16_t((8U + old_len + 3U) & ~3U);
        if (existing_ino && rec_len >= used + need) {
            write_u16(entry + 4, used);
            if (!inode_write(dir, off, entry, 8)) {
                return false;
            }
            zero_mem(entry, need);
            write_u32(entry, child);
            write_u16(entry + 4, uint16_t(rec_len - used));
            entry[6] = uint8_t(n);
            entry[7] = file_type;
            copy_mem(entry + 8, name, n);
            if (!inode_write(dir, off + used, entry, need)) {
                return false;
            }
            return write_inode(parent_ino, dir);
        }

        off += rec_len;
    }

    if (size % g_block_size != 0) {
        return false;
    }

    // Append a new directory block.
    alignas(16) uint8_t new_blk[MAX_BLOCK_SIZE];
    zero_mem(new_blk, g_block_size);
    write_u32(new_blk, child);
    write_u16(new_blk + 4, uint16_t(g_block_size));
    new_blk[6] = uint8_t(n);
    new_blk[7] = file_type;
    copy_mem(new_blk + 8, name, n);
    if (!inode_write(dir, size, new_blk, g_block_size)) {
        write_inode(parent_ino, dir);
        return false;
    }
    write_u32(dir + 4, size + g_block_size);
    return write_inode(parent_ino, dir);
}

static bool remove_dir_entry(uint32_t parent_ino, const char* name, size_t n) {
    alignas(16) uint8_t dir[MAX_INODE_SIZE];
    alignas(16) uint8_t entry[272];
    if (!read_inode(parent_ino, dir) || (read_u16(dir) & MODE_TYPE_MASK) != MODE_DIR) {
        return false;
    }
    const uint32_t size = read_u32(dir + 4);
    uint32_t off      = 0;
    uint32_t prev_off = 0;
    uint16_t prev_rec = 0;
    bool     has_prev = false;

    while (off + 8U <= size) {
        if ((off % g_block_size) == 0) {
            has_prev = false;
        }
        if (!inode_read(dir, off, entry, 8)) {
            return false;
        }
        const uint32_t child   = read_u32(entry);
        const uint16_t rec_len = read_u16(entry + 4);
        const uint8_t  ent_len = entry[6];
        if (rec_len < 8U || (rec_len & 3U) || off + rec_len > size || ent_len > rec_len - 8U) {
            return false;
        }
        if (child && ent_len == n) {
            if (!inode_read(dir, off + 8U, entry + 8, ent_len)) {
                return false;
            }
            if (bytes_eq(reinterpret_cast<const char*>(entry + 8), name, n)) {
                if (has_prev) {
                    // Merge into previous entry in the same block.
                    uint8_t prev_hdr[8];
                    if (!inode_read(dir, prev_off, prev_hdr, 8)) {
                        return false;
                    }
                    write_u16(prev_hdr + 4, uint16_t(prev_rec + rec_len));
                    return inode_write(dir, prev_off, prev_hdr, 8);
                }
                // First entry in block: just mark inode = 0.
                write_u32(entry, 0);
                return inode_write(dir, off, entry, 4);
            }
        }
        prev_off = off;
        prev_rec = rec_len;
        has_prev = true;
        off += rec_len;
    }
    return false;
}

static bool create_regular_file(const char* path, uint32_t* out_ino) {
    char parent_path[256];
    const char* name;
    size_t name_len;
    if (!split_parent(path, parent_path, sizeof(parent_path), &name, &name_len)) {
        return false;
    }
    if (is_dot_or_dotdot(name, name_len)) {
        return false;
    }
    uint32_t parent_ino;
    if (!resolve_path(parent_path, &parent_ino)) {
        return false;
    }
    alignas(16) uint8_t parent_buf[MAX_INODE_SIZE];
    if (!read_inode(parent_ino, parent_buf) || (read_u16(parent_buf) & MODE_TYPE_MASK) != MODE_DIR) {
        return false;
    }
    uint32_t existing;
    if (lookup_entry(parent_ino, name, name_len, &existing)) {
        return false;
    }
    uint32_t ino_num;
    if (!allocate_inode(false, &ino_num)) {
        return false;
    }
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    zero_mem(ino, g_inode_size);
    write_u16(ino + 0,  uint16_t(MODE_REG | 0x01A4U)); // 0644
    write_u16(ino + 26, 1);                            // i_links_count
    write_u32(ino + 100, 0);                           // i_generation

    if (!write_inode(ino_num, ino) || !add_dir_entry(parent_ino, name, name_len, ino_num, FT_REG_FILE)) {
        free_inode(ino_num, false);
        return false;
    }
    *out_ino = ino_num;
    return true;
}

static bool try_mount_at(uint32_t start_lba) {
    g_part_lba = start_lba;
    if (!disk_read(uint64_t(g_part_lba) * 512ULL + 1024ULL, g_super_buf, sizeof(g_super_buf))) {
        return false;
    }
    if (read_u16(g_super_buf + 56) != EXT2_MAGIC) {
        return false;
    }

    const uint32_t log_bs = read_u32(g_super_buf + 24);
    if (log_bs == 0)      g_block_size = 1024U;
    else if (log_bs == 1) g_block_size = 2048U;
    else if (log_bs == 2) g_block_size = 4096U;
    else return false;

    g_total_inodes     = read_u32(g_super_buf + 0);
    g_total_blocks     = read_u32(g_super_buf + 4);
    g_first_data_block = read_u32(g_super_buf + 20);
    g_blocks_per_group = read_u32(g_super_buf + 32);
    g_inodes_per_group = read_u32(g_super_buf + 40);
    const uint32_t rev = read_u32(g_super_buf + 76);

    if (rev == 0) {
        g_inode_size = 128U;
        g_first_ino  = 11U;
    } else {
        g_inode_size = read_u16(g_super_buf + 88);
        g_first_ino  = read_u32(g_super_buf + 84);
    }

    if (!g_total_blocks || !g_total_inodes || !g_blocks_per_group || !g_inodes_per_group) {
        return false;
    }
    if (g_inode_size < 128U || (g_inode_size & (g_inode_size - 1U)) ||
        g_inode_size > g_block_size || g_inode_size > MAX_INODE_SIZE) {
        return false;
    }
    if (g_blocks_per_group > g_block_size * 8U || g_inodes_per_group > g_block_size * 8U) {
        return false;
    }
    if (g_total_blocks <= g_first_data_block) {
        return false;
    }

    g_groups           = ((g_total_blocks - g_first_data_block - 1U) / g_blocks_per_group) + 1U;
    g_group_desc_block = g_first_data_block + 1U;
    g_mounted          = true;
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

namespace ext2 {

bool mount() {
    g_mounted = false;

    uint8_t mbr[512];
    if (!ata_read_sector(0, mbr)) {
        return false;
    }

    // 1. Try MBR Linux partition (type 0x83).
    if (mbr[510] == 0x55 && mbr[511] == 0xAA) {
        for (uint32_t i = 0; i < 4U; ++i) {
            const uint8_t* e = mbr + 446 + i * 16;
            if (e[4] == 0x83) {
                const uint32_t lba = read_u32(e + 8);
                if (lba && try_mount_at(lba)) {
                    return true;
                }
            }
        }
    }

    // 2. Fallback: raw disk image (no partition table, ext2 starts at LBA 0).
    return try_mount_at(0);
}

bool is_mounted() {
    return g_mounted;
}

bool stat(const char* path, Stat* out) {
    if (!g_mounted || !path || !out) {
        return false;
    }
    uint32_t ino_num;
    if (!resolve_path(path, &ino_num)) {
        return false;
    }
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    if (!read_inode(ino_num, ino)) {
        return false;
    }
    const uint16_t mode = read_u16(ino + 0);
    out->inode  = ino_num;
    out->size   = read_u32(ino + 4);
    out->blocks = read_u32(ino + 28);
    out->mode   = mode;
    out->links  = read_u16(ino + 26);
    out->type   = mode_to_file_type(mode);
    return true;
}

bool list_dir(const char* path, DirEntry* out, size_t capacity, size_t* count) {
    if (count) {
        *count = 0;
    }
    if (!g_mounted || !path || (!out && capacity)) {
        return false;
    }
    uint32_t dir_ino;
    if (!resolve_path(path, &dir_ino)) {
        return false;
    }
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    alignas(16) uint8_t entry[272];
    if (!read_inode(dir_ino, ino) || (read_u16(ino) & MODE_TYPE_MASK) != MODE_DIR) {
        return false;
    }

    const uint32_t size = read_u32(ino + 4);
    uint32_t off = 0;
    size_t written = 0;

    while (off + 8U <= size) {
        if (!inode_read(ino, off, entry, 8)) {
            return false;
        }
        const uint32_t child   = read_u32(entry);
        const uint16_t rec_len = read_u16(entry + 4);
        const uint8_t  ent_len = entry[6];
        const uint8_t  ft      = entry[7];
        if (rec_len < 8U || (rec_len & 3U) || off + rec_len > size || ent_len > rec_len - 8U) {
            return false;
        }
        if (child && written < capacity) {
            if (!inode_read(ino, off + 8U, entry + 8, ent_len)) {
                return false;
            }
            DirEntry& dst = out[written];
            dst.inode    = child;
            dst.type     = dir_ft_to_file_type(ft, child);
            dst.name_len = ent_len;
            copy_mem(dst.name, entry + 8, ent_len);
            dst.name[ent_len] = '\0';
            ++written;
        }
        off += rec_len;
    }

    if (count) {
        *count = written;
    }
    return true;
}

bool read_file(const char* path, void* destination, size_t capacity, size_t* bytes_read) {
    if (bytes_read) {
        *bytes_read = 0;
    }
    if (!g_mounted || !path || (!destination && capacity)) {
        return false;
    }
    uint32_t ino_num;
    if (!resolve_path(path, &ino_num)) {
        return false;
    }
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    if (!read_inode(ino_num, ino) || (read_u16(ino) & MODE_TYPE_MASK) != MODE_REG) {
        return false;
    }
    const uint32_t size = read_u32(ino + 4);
    if (size > capacity) {
        return false;
    }
    if (size && !inode_read(ino, 0, static_cast<uint8_t*>(destination), size)) {
        return false;
    }
    if (bytes_read) {
        *bytes_read = size;
    }
    return true;
}

bool write_file(const char* path, const void* source, size_t size) {
    if (!g_mounted || !path || (!source && size) || size > 0xFFFFFFFFU) {
        return false;
    }
    uint32_t ino_num;
    if (!resolve_path(path, &ino_num)) {
        if (!create_regular_file(path, &ino_num)) {
            return false;
        }
    }
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    if (!read_inode(ino_num, ino) || (read_u16(ino) & MODE_TYPE_MASK) != MODE_REG) {
        return false;
    }
    if (!truncate_inode(ino)) {
        write_inode(ino_num, ino);
        return false;
    }
    if (size && !inode_write(ino, 0, static_cast<const uint8_t*>(source), size)) {
        write_u32(ino + 4, 0);
        write_inode(ino_num, ino);
        return false;
    }
    write_u32(ino + 4, uint32_t(size));
    return write_inode(ino_num, ino);
}

bool append_file(const char* path, const void* source, size_t size) {
    if (!g_mounted || !path || (!source && size) || size > 0xFFFFFFFFU) {
        return false;
    }
    uint32_t ino_num;
    if (!resolve_path(path, &ino_num)) {
        return false;
    }
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    if (!read_inode(ino_num, ino) || (read_u16(ino) & MODE_TYPE_MASK) != MODE_REG) {
        return false;
    }
    const uint32_t old_size = read_u32(ino + 4);
    if (size > 0xFFFFFFFFU - old_size) {
        return false;
    }
    if (size && !inode_write(ino, old_size, static_cast<const uint8_t*>(source), size)) {
        write_inode(ino_num, ino);
        return false;
    }
    write_u32(ino + 4, old_size + uint32_t(size));
    return write_inode(ino_num, ino);
}

bool mkdir(const char* path) {
    if (!g_mounted || !path) {
        return false;
    }
    char parent_path[256];
    const char* name;
    size_t name_len;
    if (!split_parent(path, parent_path, sizeof(parent_path), &name, &name_len)) {
        return false;
    }
    if (is_dot_or_dotdot(name, name_len)) {
        return false;
    }
    uint32_t parent_ino;
    if (!resolve_path(parent_path, &parent_ino)) {
        return false;
    }
    alignas(16) uint8_t parent_buf[MAX_INODE_SIZE];
    if (!read_inode(parent_ino, parent_buf) || (read_u16(parent_buf) & MODE_TYPE_MASK) != MODE_DIR) {
        return false;
    }
    uint32_t existing;
    if (lookup_entry(parent_ino, name, name_len, &existing)) {
        return false;
    }

    uint32_t new_ino = 0;
    if (!allocate_inode(true, &new_ino)) {
        return false;
    }
    uint32_t data_blk = 0;
    if (!allocate_block(&data_blk)) {
        free_inode(new_ino, true);
        return false;
    }

    // Build "." and ".." entries in the new directory's first block.
    alignas(16) uint8_t dir_blk[MAX_BLOCK_SIZE];
    zero_mem(dir_blk, g_block_size);
    // "." entry (12 bytes)
    write_u32(dir_blk + 0, new_ino);
    write_u16(dir_blk + 4, 12);
    dir_blk[6] = 1;
    dir_blk[7] = FT_DIR;
    dir_blk[8] = '.';
    // ".." entry (rest of block)
    write_u32(dir_blk + 12, parent_ino);
    write_u16(dir_blk + 16, uint16_t(g_block_size - 12U));
    dir_blk[18] = 2;
    dir_blk[19] = FT_DIR;
    dir_blk[20] = '.';
    dir_blk[21] = '.';

    if (!write_block(data_blk, dir_blk)) {
        free_block(data_blk);
        free_inode(new_ino, true);
        return false;
    }

    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    zero_mem(ino, g_inode_size);
    write_u16(ino + 0,  uint16_t(MODE_DIR | 0x01EDU)); // 0755
    write_u32(ino + 4,  g_block_size);                 // i_size
    write_u16(ino + 26, 2);                            // i_links_count (. and parent entry)
    write_u32(ino + 28, g_block_size / 512U);          // i_blocks
    write_u32(ino + 40, data_blk);                     // i_block[0]

    if (!write_inode(new_ino, ino) || !add_dir_entry(parent_ino, name, name_len, new_ino, FT_DIR)) {
        free_block(data_blk);
        free_inode(new_ino, true);
        return false;
    }

    // Re-read parent inode (add_dir_entry may have modified it) and bump link count.
    if (!read_inode(parent_ino, parent_buf)) {
        return false;
    }
    write_u16(parent_buf + 26, uint16_t(read_u16(parent_buf + 26) + 1));
    return write_inode(parent_ino, parent_buf);
}

bool unlink(const char* path) {
    if (!g_mounted || !path) {
        return false;
    }
    char parent_path[256];
    const char* name;
    size_t name_len;
    if (!split_parent(path, parent_path, sizeof(parent_path), &name, &name_len)) {
        return false;
    }
    if (is_dot_or_dotdot(name, name_len)) {
        return false;
    }
    uint32_t parent_ino;
    if (!resolve_path(parent_path, &parent_ino)) {
        return false;
    }
    uint32_t target_ino;
    if (!lookup_entry(parent_ino, name, name_len, &target_ino)) {
        return false;
    }
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    if (!read_inode(target_ino, ino)) {
        return false;
    }
    if ((read_u16(ino) & MODE_TYPE_MASK) == MODE_DIR) {
        return false; // Use rmdir() for directories.
    }
    if (!remove_dir_entry(parent_ino, name, name_len)) {
        return false;
    }

    const uint16_t links = read_u16(ino + 26);
    if (links > 1) {
        write_u16(ino + 26, uint16_t(links - 1));
        return write_inode(target_ino, ino);
    }

    if (!truncate_inode(ino)) {
        write_u16(ino + 26, 0);
        write_u32(ino + 20, 1); // i_dtime
        write_inode(target_ino, ino);
        return false;
    }
    zero_mem(ino, g_inode_size); // fully clear freed inode
    if (!write_inode(target_ino, ino)) {
        return false;
    }
    return free_inode(target_ino, false);
}

bool rmdir(const char* path) {
    if (!g_mounted || !path) {
        return false;
    }
    char parent_path[256];
    const char* name;
    size_t name_len;
    if (!split_parent(path, parent_path, sizeof(parent_path), &name, &name_len)) {
        return false;
    }
    if (is_dot_or_dotdot(name, name_len)) {
        return false;
    }
    uint32_t parent_ino;
    if (!resolve_path(parent_path, &parent_ino)) {
        return false;
    }
    uint32_t target_ino;
    if (!lookup_entry(parent_ino, name, name_len, &target_ino)) {
        return false;
    }
    if (target_ino == ROOT_INODE) {
        return false;
    }
    alignas(16) uint8_t ino[MAX_INODE_SIZE];
    if (!read_inode(target_ino, ino) || (read_u16(ino) & MODE_TYPE_MASK) != MODE_DIR) {
        return false;
    }
    if (!is_dir_empty(target_ino)) {
        return false;
    }
    if (!remove_dir_entry(parent_ino, name, name_len)) {
        return false;
    }

    // Decrement parent link count.
    alignas(16) uint8_t parent_buf[MAX_INODE_SIZE];
    if (!read_inode(parent_ino, parent_buf)) {
        return false;
    }
    const uint16_t plinks = read_u16(parent_buf + 26);
    if (plinks > 0) {
        write_u16(parent_buf + 26, uint16_t(plinks - 1));
        if (!write_inode(parent_ino, parent_buf)) {
            return false;
        }
    }

    if (!truncate_inode(ino)) {
        write_u16(ino + 26, 0);
        write_u32(ino + 20, 1);
        write_inode(target_ino, ino);
        return false;
    }
    zero_mem(ino, g_inode_size); // fully clear freed inode
    if (!write_inode(target_ino, ino)) {
        return false;
    }
    return free_inode(target_ino, true);
}

} // namespace ext2