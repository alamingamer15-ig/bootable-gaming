#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="${ROOT}/build/bootable-gaming.img"
LOG="${ROOT}/build/qemu-serial.log"
[[ -f "$IMAGE" ]] || { echo "Missing disk image: $IMAGE" >&2; exit 1; }
rm -f "$LOG"
set +e
timeout 12s qemu-system-x86_64 \
  -machine pc \
  -m 128M \
  -drive "file=$IMAGE,format=raw,if=ide" \
  -boot c \
  -display none \
  -monitor none \
  -serial "file:$LOG" \
  -no-reboot
STATUS=$?
set -e
if ! grep -q "GAMELOADER_GRUB_BOOT_OK" "$LOG"; then
  echo "GRUB did not reach its serial boot marker (QEMU status: $STATUS)." >&2
  cat "$LOG" >&2 || true
  exit 1
fi
echo "PASS: GRUB 2 booted the BIOS disk image."
cat "$LOG"
