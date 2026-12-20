#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="${ROOT}/build/bootable-gaming.qcow2"
RAW="${ROOT}/build/bootable-gaming-test.raw"
LOG="${ROOT}/build/qemu-serial.log"
[[ -f "$IMAGE" ]] || { echo "Missing QCOW2 disk: $IMAGE" >&2; exit 1; }
qemu-img info --output=json "$IMAGE" | grep -q '"virtual-size": 1073741824' || {
  echo "Disk is not a 1 GiB virtual QCOW2 image." >&2
  qemu-img info "$IMAGE" >&2
  exit 1
}
trap 'rm -f "$RAW"' EXIT
qemu-img convert -f qcow2 -O raw "$IMAGE" "$RAW"
sfdisk --json "$RAW" | grep -q '"type": "83"' || {
  echo "Expected an MBR Linux (0x83) partition." >&2
  sfdisk --dump "$RAW" >&2 || true
  exit 1
}
rm -f "$LOG"
set +e
timeout 12s qemu-system-x86_64 \
  -machine pc -m 128M \
  -drive "file=$IMAGE,format=qcow2,if=ide" \
  -boot c -display none -monitor none \
  -serial "file:$LOG" -no-reboot
STATUS=$?
set -e
if ! grep -q "GAMELOADER_GRUB_BOOT_OK" "$LOG"; then
  echo "GRUB did not reach its boot marker (QEMU status: $STATUS)." >&2
  cat "$LOG" >&2 || true
  exit 1
fi
if ! grep -q "GAMELOADER_KERNEL_OK" "$LOG"; then
  echo "GameLoader kernel did not reach its success marker (QEMU status: $STATUS)." >&2
  cat "$LOG" >&2 || true
  exit 1
fi
echo "PASS: GRUB loaded GameLoader and the x86-64 kernel reached long mode."
cat "$LOG"
