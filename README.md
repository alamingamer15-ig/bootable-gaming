# bootable-gaming

**Forget gaming in Windows. We're gaming in legacy BIOS mode.**

An early-stage x86-64 gaming system. The current milestone is establishing a reliable GRUB 2 BIOS boot environment; the GameLoader kernel and game runtime come next.

## Current boot design

- Firmware: legacy BIOS / CSM.
- Bootloader: GNU GRUB 2, BIOS El Torito boot.
- Boot medium: partitionless ISO 9660 image; no disk partition table is used.
- Save storage: separate 1 GiB virtual QCOW2 disk, dynamically allocated as data is written.
- GRUB loads from the ISO. The save disk is attached separately for GameLoader to initialize and use.
- GameLoader will need its own storage interface after GRUB hands over control.

The first milestone deliberately stops in GRUB after printing a serial marker. It does not yet load a GameLoader kernel.

## Boot image contents

- `/boot/grub/grub.cfg`: GRUB menu configuration.
- `/boot/gameloader/games/`: future game image directory.

## Save disk

The build creates `build/save-data.qcow2` with a 1 GiB virtual capacity and no preallocation. Its physical file starts small and grows as data is written, up to the virtual capacity.

The QCOW2 disk is initially blank. GameLoader will be responsible for detecting it, initializing its filesystem, and managing save files. It is a separate virtual disk, not a partition inside the boot ISO.

## Build and test

On Ubuntu/Debian, install:

```sh
sudo apt-get install grub-pc-bin grub-common xorriso qemu-utils qemu-system-x86
```

Build the BIOS boot ISO and save disk:

```sh
bash grub/build.sh
```

Boot-test the ISO with the save disk attached:

```sh
bash grub/test-qemu.sh
```

Outputs:

- `build/bootable-gaming.iso`
- `build/save-data.qcow2`
- `build/qemu-serial.log`

GitHub Actions builds both images and checks that GRUB reaches its serial boot marker with the QCOW2 disk attached.
