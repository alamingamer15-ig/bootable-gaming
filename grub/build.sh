#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${ROOT}/build"
MOUNT="${OUT}/disk-mount"
RAW="${OUT}/bootable-gaming.raw"
QCOW2="${OUT}/bootable-gaming.qcow2"
DISK_SIZE="${DISK_SIZE:-1G}"
LOOP=""
PART=""
for tool in qemu-img sfdisk losetup mkfs.ext2 grub-install mount; do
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
# Create an MBR with one bootable Linux partition, starting at 1 MiB.
truncate -s "$DISK_SIZE" "$RAW"
printf 'label: dos\nunit: sectors\n\nstart=2048, type=83, bootable\n' | sudo sfdisk "$RAW"
# Attach with partition scanning so the kernel exposes /dev/loopNp1.
LOOP="$(sudo losetup --find --show --partscan "$RAW")"
PART="${LOOP}p1"
for _ in {1..50}; do
  [[ -b "$PART" ]] && break
  sleep 0.1
done
[[ -b "$PART" ]] || { echo "Partition device was not created: $PART" >&2; exit 1; }
sudo mkfs.ext2 -F -L BOOTABLE_GAMING "$PART"
sudo mount "$PART" "$MOUNT"
sudo mkdir -p "$MOUNT/boot/grub" "$MOUNT/boot/gameloader/games" "$MOUNT/boot/gameloader/saves"
sudo install -m 0644 "$ROOT/grub/grub.cfg" "$MOUNT/boot/grub/grub.cfg"
# GRUB embeds core.img in the MBR gap before partition 1; no blocklists needed.
sudo grub-install --target=i386-pc --boot-directory="$MOUNT/boot" --recheck --modules="biosdisk part_msdos ext2 normal configfile serial terminal" "$LOOP"
sync
sudo umount "$MOUNT"
sudo losetup -d "$LOOP"
LOOP=""
qemu-img convert -f raw -O qcow2 -o preallocation=off "$RAW" "$QCOW2"
qemu-img info "$QCOW2"
echo "Created bootable disk: $QCOW2"
echo "Layout: MBR + one EXT2 partition (1 MiB aligned)"
echo "Virtual capacity: $DISK_SIZE (QCOW2 grows as data is written)"
