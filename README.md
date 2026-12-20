# bootable-gaming

**Forget gaming in Windows. We're gaming in legacy BIOS mode.**

An early-stage x86-64 gaming system. GRUB 2 loads the GameLoader kernel using Multiboot2.

## Current boot chain

1. Legacy BIOS / CSM loads GRUB 2 (i386-pc).
2. GRUB loads `/boot/gameloader/kernel.elf` from EXT2.
3. GameLoader enters 64-bit long mode and validates the Multiboot2 handoff.
4. The kernel's own ATA PIO driver locates the MBR EXT2 partition and mounts it.
5. The kernel creates `/boot/gameloader/saves/write-test.dat`, writes a marker, then reads it back and verifies the bytes.

## EXT2 driver

- ATA primary-master PIO, LBA28, 512-byte sectors, read and write.
- MBR scan for the first Linux (0x83) partition.
- EXT2 superblock, group descriptors, inode/block bitmaps, and inode tables.
- 1 KiB, 2 KiB, and 4 KiB filesystem blocks.
- Path lookup through existing directories.
- Regular-file creation in an existing directory.
- File overwrite/truncate and append.
- Block and inode allocation; block freeing on file overwrite.
- Twelve direct blocks and one single-indirect block.
- No journaling, symlinks, double/triple-indirect blocks, directory creation, concurrent access, or secondary/NVMe devices. This is an early single-threaded driver; unexpected power loss during metadata updates can corrupt the filesystem.

GRUB's filesystem code is not used after kernel handoff.

## Disk layout

- Legacy BIOS / CSM, GRUB 2 (i386-pc), MBR.
- One dynamically allocated 1 GiB QCOW2 disk.
- One EXT2 partition starting at sector 2048.
- Game saves live under `/boot/gameloader/saves/`.

## Build and test

```sh
sudo apt-get install nasm g++ binutils grub-pc-bin grub-common e2fsprogs util-linux qemu-utils qemu-system-x86
bash grub/build.sh
bash grub/test-qemu.sh
```

The QEMU test verifies that GameLoader itself creates a file on EXT2, writes data, and reads the data back.
