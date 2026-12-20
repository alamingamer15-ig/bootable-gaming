#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="${ROOT}/build/bootable-gaming.iso"
SAVE_IMAGE="${ROOT}/build/save-data.qcow2"
LOG="${ROOT}/build/qemu-serial.log"

[[ -f "$IMAGE" ]] || { echo "Missing boot ISO: $IMAGE" >&2; exit 1; }
[[ -f "$SAVE_IMAGE" ]] || { echo "Missing save disk: $SAVE_IMAGE" >&2; exit 1; }

qemu-img info --output=json "$SAVE_IMAGE" | grep -q '"virtual-size": 1073741824' || {
  echo "Save disk is not a 1 GiB virtual QCOW2 disk." >&2
  qemu-img info "$SAVE_IMAGE" >&2
  exit 1
}

rm -f "$LOG"
set +e
timeout 12s qemu-system-x86_64 \
  -machine pc \
  -m 128M \
  -cdrom "$IMAGE" \
  -drive "file=$SAVE_IMAGE,format=qcow2,if=ide" \
  -boot d \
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

echo "PASS: GRUB 2 booted the partitionless BIOS ISO with the save disk attached."
cat "$LOG"
