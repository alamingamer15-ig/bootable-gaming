#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${ROOT}/build"
MOUNT="${OUT}/disk-mount"
RAW="${OUT}/bootable-gaming.raw"
QCOW2="${OUT}/bootable-gaming.qcow2"
DISK_SIZE="${DISK_SIZE:-1G}"
LOOP=""
for tool in qemu-img losetup mkfs.ext2 grub-install mount; do
  command -v "$tool" >/dev/null 2>&1 || { echo "Missing required tool: $tool" >&2; exit 1; }
done
mkdir -p "$OUT" "$MOUNT"
rm -f "$RAW" "$QCOW2"
cleanup() {
  if mountpoint -q "$MOUNT"; then sudo umount "$MOUNT" || true; fi
  if [[ -n "$LOOP" ]]; then sudo losetup -d "$LOOP" || true; fi
  rm -f "$RAW"
}
trap cleanup EXIT
# One EXT2 filesystem fills the disk; no MBR/GPT partition table is created.
# GRUB uses its blocklist fallback because this superfloppy has no embedding gap.
truncate -s "$DISK_SIZE" "$RAW"
LOOP="$(sudo losetup --find --show "$RAW")"
sudo mkfs.ext2 -F -L BOOTABLE_GAMING "$LOOP"
sudo mount "$LOOP" "$MOUNT"
sudo mkdir -p "$MOUNT/boot/grub" "$MOUNT/boot/gameloader/games" "$MOUNT/boot/gameloader/saves"
sudo install -m 0644 "$ROOT/grub/grub.cfg" "$MOUNT/boot/grub/grub.cfg"
sudo grub-install --target=i386-pc --boot-directory="$MOUNT/boot" --force --recheck --modules="biosdisk ext2 normal configfile serial terminal" "$LOOP"
CORE_IMAGE="$MOUNT/boot/grub/i386-pc/core.img"
if [[ -f "$CORE_IMAGE" ]]; then
  sudo chattr +i "$CORE_IMAGE"
else
  echo "GRUB core image was not created: $CORE_IMAGE" >&2
  exit 1
fi
sync
sudo umount "$MOUNT"
sudo losetup -d "$LOOP"
LOOP=""
qemu-img convert -f raw -O qcow2 -o preallocation=off "$RAW" "$QCOW2"
qemu-img info "$QCOW2"
echo "Created bootable disk: $QCOW2"
echo "Virtual capacity: $DISK_SIZE (QCOW2 grows as data is written)"
