# bootable-gaming

**Forget gaming in Windows. We're gaming in legacy BIOS mode.**

An early-stage x86-64 gaming system. GRUB 2 loads the GameLoader kernel, which performs its own transition into 64-bit long mode.

## Current boot chain

1. Legacy BIOS / CSM loads GRUB 2 (i386-pc) from the virtual hard disk.
2. GRUB reads the EXT2 partition and loads `/boot/gameloader/kernel.elf` using Multiboot2.
3. GameLoader's assembly entry checks CPU long-mode support, builds temporary identity-mapped page tables, and switches from 32-bit protected mode into 64-bit long mode.
4. The freestanding C++ kernel initializes COM1 serial output, validates the Multiboot2 boot magic, prints its boot status, and halts.

The current kernel is a bring-up milestone, not yet a complete game runtime. It does not yet initialize graphics, keyboard input, interrupts, memory management, storage drivers, or game execution.

## Disk design

- Firmware: legacy BIOS / CSM.
- Bootloader: GNU GRUB 2 (i386-pc).
- Main artifact: one growable QCOW2 virtual hard disk.
- Partition table: MBR (DOS).
- Partitions: one bootable Linux partition (type 0x83), starting at the 1 MiB boundary.
- Filesystem: EXT2 on the single partition.
- Default virtual capacity: 1 GiB. QCOW2 allocates host storage as data is written.
- Save data lives on the same filesystem at `/boot/gameloader/saves/`.

The image is a hard-disk image, not an ISO. QEMU attaches it as an IDE disk and boots from it.

## Repository layout

- `GameLoader/arch/x86_64/entry.asm`: Multiboot2 header and 32-to-64-bit bootstrap.
- `GameLoader/kernel/main.cpp`: freestanding C++ kernel entry and serial diagnostics.
- `GameLoader/linker.ld`: ELF64 kernel layout.
- `GameLoader/build.sh`: kernel build and Multiboot2 validation.
- `grub/`: GRUB configuration, disk creation, and QEMU boot test.

## Disk contents

- MBR: GRUB BIOS boot code.
- Post-MBR gap: embedded GRUB core image.
- Partition 1: EXT2 filesystem.
- `/boot/grub/grub.cfg`: GRUB menu configuration.
- `/boot/gameloader/kernel.elf`: GameLoader kernel.
- `/boot/gameloader/games/`: future game payload directory.
- `/boot/gameloader/saves/`: save-data directory.

GRUB's filesystem drivers do not remain available automatically after the kernel takes control. GameLoader will need its own disk and EXT2 access code before it can load games or save data.

## Build and test

On Ubuntu/Debian, install:

```sh
sudo apt-get install nasm g++ binutils grub-pc-bin grub-common e2fsprogs util-linux qemu-utils qemu-system-x86
```

Build the 1 GiB growable QCOW2 disk:

```sh
bash grub/build.sh
```

Boot-test it in QEMU:

```sh
bash grub/test-qemu.sh
```

The test validates the MBR partition and checks that GRUB transfers control to the x86-64 GameLoader kernel.

Output:

- `build/bootable-gaming.qcow2`
- `build/qemu-serial.log`

Set `DISK_SIZE` when building to change the virtual capacity, for example `DISK_SIZE=2G bash grub/build.sh`.
