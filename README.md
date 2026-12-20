# bootable-gaming

**Forget gaming in Windows. We're gaming in legacy BIOS mode.**

An early-stage x86-64 gaming system. The current milestone is establishing a reliable GRUB 2 BIOS boot environment; the GameLoader kernel and game runtime come next.

## Current boot design

- Firmware: legacy BIOS / CSM.
- Bootloader: GNU GRUB 2, installed for `i386-pc`.
- Disk: 64 MiB raw USB-style disk image with an MBR partition table.
- Filesystem: EXT2, labelled `GAME_PARTITION`.
- GRUB modules: BIOS disk, MBR partition map, EXT2, normal menu, serial terminal.
- GRUB remains responsible for boot-time filesystem access. GameLoader will receive the required boot information and will need its own storage interface after GRUB hands over control.

The first milestone deliberately stops in GRUB after printing a serial marker. It does not yet load a GameLoader kernel.

## Disk layout

- LBA 0: GRUB BIOS boot code / MBR.
- LBA 2048 onward: EXT2 `GAME_PARTITION`.
- `/boot/grub/grub.cfg`: GRUB menu configuration.
- `/boot/gameloader/games/`: future game image directory.
- `/boot/gameloader/saves/`: future save directory.

## Build and test

On Ubuntu/Debian, install:

```sh
sudo apt-get install grub-pc-bin grub-common e2fsprogs fdisk util-linux qemu-system-x86
```

Build the raw BIOS disk image:

```sh
bash grub/build.sh
```

Boot-test it in QEMU:

```sh
bash grub/test-qemu.sh
```

Output: `build/bootable-gaming.img`.

GitHub Actions builds the image and checks that GRUB reaches its serial boot marker. The same image can later be written to a USB drive; it is not a CD image.
