#pragma once
#include <stddef.h>
#include <stdint.h>

namespace ext2 {

enum class FileType : uint8_t {
    Unknown   = 0,
    Regular   = 1,
    Directory = 2,
    Symlink   = 3,
    Other     = 4,
};

struct Stat {
    uint32_t inode;
    uint32_t size;
    uint32_t blocks;
    uint16_t mode;
    uint16_t links;
    FileType type;
};

struct DirEntry {
    uint32_t inode;
    FileType type;
    uint8_t  name_len;
    char     name[256];
};

bool mount();
bool is_mounted();

bool stat(const char* path, Stat* out);
bool list_dir(const char* path, DirEntry* out, size_t capacity, size_t* count);

bool read_file(const char* path, void* destination, size_t capacity, size_t* bytes_read = nullptr);
bool write_file(const char* path, const void* source, size_t size);
bool append_file(const char* path, const void* source, size_t size);

bool mkdir(const char* path);
bool unlink(const char* path);
bool rmdir(const char* path);

} // namespace ext2