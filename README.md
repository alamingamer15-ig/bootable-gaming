# bootable-gaming

**Forget gaming in Windows. We're gaming in legacy BIOS mode.**

An early-stage x86-64 gaming system. GRUB 2 loads the GameLoader kernel, which switches into 64-bit long mode.

## Current boot chain

1. Legacy BIOS / CSM loads GRUB 2 (i386-pc).
2. GRUB reads EXT2 and loads `/boot/gameloader/kernel.elf` using Multiboot2.
3. GameLoader enters long mode, initializes serial output, and validates the Multiboot2 handoff.
4. Its own ATA PIO driver reads the MBR, locates the Linux partition, mounts EXT2, resolves a file path, and reads a test file.

## Read-only storage support

- ATA primary-master PIO using LBA28 and 512-byte sectors.
- First MBR partition with type 0x83.
- EXT2 superblock and block-group descriptor parsing.
- 1 KiB, 2 KiB, and 4 KiB block sizes.
- Directory path traversal and regular-file reads.
- Twelve direct and one single-indirect data block pointer.
- No writes, allocation, deletion, symlinks, double/triple-indirect blocks, or secondary IDE/SATA/NVMe devices yet.

The QEMU test checks the kernel's own driver by reading `/boot/gameloader/ext2-test.txt` and validating its contents. GRUB's filesystem driver is not used after handoff.

## Disk design

- Legacy BIOS / CSM, GRUB 2 (i386-pc), MBR partition table.
- One growable 1 GiB QCOW2 disk with one EXT2 partition starting at sector 2048.
- Saves will live under `/boot/gameloader/saves/`.

## Source layout

- `GameLoader/arch/x86_64/entry.asm`: Multiboot2 bootstrap.
- `GameLoader/kernel/main.cpp`: kernel entry and storage smoke test.
- `GameLoader/kernel/ext2.cpp`, `ext2.hpp`: ATA PIO and read-only EXT2 driver.
- `grub/`: GRUB configuration, disk image creation, and QEMU test.

## Build and test

```sh
sudo apt-get install nasm g++ binutils grub-pc-bin grub-common e2fsprogs util-linux qemu-utils qemu-system-x86
bash grub/build.sh
bash grub/test-qemu.sh
```

Artifacts: `build/bootable-gaming.qcow2` and `build/qemu-serial.log`.
