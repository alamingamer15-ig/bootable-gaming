#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${ROOT}/build"
ISO_ROOT="${OUT}/iso-root"
IMAGE="${OUT}/bootable-gaming.iso"
SAVE_IMAGE="${OUT}/save-data.qcow2"
SAVE_SIZE="${SAVE_DISK_SIZE:-1G}"

for tool in grub-mkrescue qemu-img; do
  command -v "$tool" >/dev/null 2>&1 || {
    echo "Missing required tool: $tool" >&2
    exit 1
  }
done

rm -rf "$ISO_ROOT"
mkdir -p "$ISO_ROOT/boot/grub" "$ISO_ROOT/boot/gameloader/games"

install -m 0644 "$ROOT/grub/grub.cfg" "$ISO_ROOT/boot/grub/grub.cfg"

rm -f "$IMAGE" "$SAVE_IMAGE"
grub-mkrescue -o "$IMAGE" "$ISO_ROOT"
qemu-img create -f qcow2 -o preallocation=off "$SAVE_IMAGE" "$SAVE_SIZE"

echo "Created BIOS boot ISO: $IMAGE"
echo "Created growable save disk: $SAVE_IMAGE ($SAVE_SIZE virtual size)"
