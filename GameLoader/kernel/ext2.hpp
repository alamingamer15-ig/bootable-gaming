#pragma once
#include <stddef.h>
#include <stdint.h>
namespace ext2 {
bool mount();
bool read_file(const char* path, void* destination, size_t capacity, size_t* bytes_read);
bool write_file(const char* path, const void* source, size_t bytes);
bool append_file(const char* path, const void* source, size_t bytes);
}