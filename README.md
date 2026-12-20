# bootable-gaming

**Forget gaming in Windows. We're gaming in legacy BIOS mode.**

An early-stage x86-64 gaming system. The current milestone is establishing a GRUB 2 BIOS boot environment; the GameLoader kernel and game runtime come next.

## Disk design

- Firmware: legacy BIOS / CSM.
- Bootloader: GNU GRUB 2 (i386-pc).
- Main artifact: one growable QCOW2 virtual hard disk.
- Partition table: MBR (DOS).
- Partitions: one bootable Linux partition (type 0x83), starting at the 1 MiB boundary.
- Filesystem: EXT2 on the single partition.
- Default virtual capacity: 1 GiB. QCOW2 allocates host storage as data is written.
- Save data lives on the same filesystem at /boot/gameloader/saves/.

The image is a hard-disk image, not an ISO. QEMU attaches it as an IDE disk and boots from it.

## GRUB installation

The MBR boot code loads GRUB's embedded core image from the unpartitioned space between the MBR and the first partition. The EXT2 filesystem lives inside partition 1. This gives GRUB a proper embedding area and avoids the fragile filesystem-blocklist fallback used by the previous partitionless layout.

## Disk contents

- MBR: GRUB BIOS boot code.
- Post-MBR gap: embedded GRUB core image.
- Partition 1: EXT2 filesystem.
- /boot/grub/grub.cfg: GRUB menu configuration.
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

The test checks the MBR partition type and boots the image using legacy BIOS.

Output:

- build/bootable-gaming.qcow2
- build/qemu-serial.log

Set DISK_SIZE when building to change the virtual capacity, for example DISK_SIZE=2G bash grub/build.sh.
