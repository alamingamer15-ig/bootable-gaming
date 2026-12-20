#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${ROOT}/build/gameloader"
mkdir -p "$OUT"

for tool in nasm g++ ld grub-file; do
  command -v "$tool" >/dev/null 2>&1 || { echo "Missing required tool: $tool" >&2; exit 1; }
done

nasm -f elf64 "$ROOT/GameLoader/arch/x86_64/entry.asm" -o "$OUT/entry.o"
g++ -std=c++20 -O2 -Wall -Wextra -Werror \
  -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector \
  -fno-pic -fno-pie -fno-builtin -mno-red-zone -mno-mmx -mno-sse -mno-sse2 \
  -mcmodel=small -m64 -c "$ROOT/GameLoader/kernel/main.cpp" -o "$OUT/main.o"
ld -m elf_x86_64 -nostdlib -z max-page-size=0x1000 \
  -T "$ROOT/GameLoader/linker.ld" "$OUT/entry.o" "$OUT/main.o" \
  -o "$OUT/kernel.elf"

grub-file --is-x86-multiboot2 "$OUT/kernel.elf"
echo "Built Multiboot2 x86-64 GameLoader kernel: $OUT/kernel.elf"
