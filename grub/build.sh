#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${ROOT}/build"
IMAGE="${OUT}/bootable-gaming.img"
MOUNT="${OUT}/mnt"
SIZE_MIB="${DISK_SIZE_MIB:-64}"
LOOP=""
cleanup() {
  set +e
  mountpoint -q "$MOUNT" && sudo umount "$MOUNT"
  if [[ -n "$LOOP" ]]; then sudo losetup -d "$LOOP"; fi
}
trap cleanup EXIT
mkdir -p "$OUT" "$MOUNT"
rm -f "$IMAGE"
truncate -s "${SIZE_MIB}M" "$IMAGE"
sudo sfdisk "$IMAGE" <<'PARTITION'
label: dos
unit: sectors

start=2048, type=83, bootable
PARTITION
LOOP="$(sudo losetup --find --show --partscan "$IMAGE")"
PART="${LOOP}p1"
for _ in {1..20}; do
  [[ -b "$PART" ]] && break
  sleep 0.1
done
[[ -b "$PART" ]] || { echo "Partition device was not created: $PART" >&2; exit 1; }
sudo mkfs.ext2 -F -L GAME_PARTITION "$PART"
sudo mount "$PART" "$MOUNT"
sudo mkdir -p "$MOUNT/boot/grub" "$MOUNT/boot/gameloader/games" "$MOUNT/boot/gameloader/saves"
sudo install -m 0644 "$ROOT/grub/grub.cfg" "$MOUNT/boot/grub/grub.cfg"
sudo grub-install \
  --target=i386-pc \
  --boot-directory="$MOUNT/boot" \
  --modules="part_msdos ext2 normal configfile biosdisk serial terminal" \
  --recheck \
  "$LOOP"
sync
sudo umount "$MOUNT"
sudo losetup -d "$LOOP"
LOOP=""
echo "Created BIOS GRUB disk image: $IMAGE"
