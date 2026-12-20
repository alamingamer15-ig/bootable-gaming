# bootable-gaming

**Forget gaming in Windows. We're gaming in legacy BIOS mode.**

An early-stage x86-64 gaming system. The current milestone is establishing a GRUB 2 BIOS boot environment; the GameLoader kernel and game runtime come next.

## Disk design

- Firmware: legacy BIOS / CSM.
- Bootloader: GNU GRUB 2 (i386-pc).
- Main artifact: one growable QCOW2 virtual hard disk.
- Filesystem: one EXT2 filesystem occupying the whole disk.
- Partition table: none (no MBR/GPT partition entries).
- Default virtual capacity: 1 GiB. QCOW2 allocates host storage as data is written.
- Save data lives on the same disk at /boot/gameloader/saves/.

The image is a hard-disk image, not an ISO. QEMU attaches it as an IDE disk and boots from it.

## GRUB installation note

GRUB normally embeds core.img in an unpartitioned embedding area. A partitionless disk with a filesystem occupying the whole device has no such area. This build therefore uses GRUB's documented blocklist fallback (grub-install --force) and marks core.img immutable after installation.

This is a deliberate trade-off to keep the disk partitionless. GRUB documents this fallback as fragile: filesystem changes that relocate the core.img blocks can break booting. Keep the immutable flag in place and rebuild the image if the GRUB core needs updating.

## Disk contents

- /boot/grub/grub.cfg: GRUB menu configuration.
- /boot/grub/i386-pc/core.img: GRUB BIOS core image.
- /boot/gameloader/games/: future game payload directory.
- /boot/gameloader/saves/: save-data directory.

GRUB currently prints a serial marker and halts. It does not yet load GameLoader. After the kernel takes control, GameLoader will need its own disk and EXT2 access code; GRUB's filesystem drivers do not remain available automatically.

## Build and test

On Ubuntu/Debian, install:

```sh
sudo apt-get install grub-pc-bin grub-common e2fsprogs util-linux qemu-utils qemu-system-x86
```

Build the 1 GiB growable QCOW2 disk:

```sh
bash grub/build.sh
```

Boot-test it in QEMU:

```sh
bash grub/test-qemu.sh
```

Output:

- build/bootable-gaming.qcow2
- build/qemu-serial.log

Set DISK_SIZE when building to change the virtual capacity, for example DISK_SIZE=2G bash grub/build.sh.
