# bootable-gaming

**Forget gaming in Windows. We're gaming in firmware.**

An early-stage standalone x86-64 game loader for legacy BIOS / CSM. This is not an operating system.

## Raw USB disk layout

- LBA 0: 512-byte MBR boot sector.
- LBA 1–128: second-stage loader area (up to 64 KiB), loaded in two BIOS EDD chunks.
- LBA 2048 onward: EXT2 partition (MBR type 0x83).

The image is a raw 64 MiB disk image intended for writing directly to a USB drive, not a CD image.

## USB storage and EXT2

Runtime block I/O uses BIOS Enhanced Disk Drive services (INT 13h extensions). The MBR preserves the BIOS boot-drive number, and the 64-bit loader temporarily transitions through protected mode to real mode for each EDD sector request. A low-memory bounce buffer is used for BIOS compatibility. This allows the same BIOS-visible USB mass-storage device used to boot the loader to serve as the EXT2 disk; it does not depend on the USB device appearing as a legacy IDE primary master.

EDD support is a firmware capability: the machine's BIOS/CSM must expose the boot device through INT 13h extensions and support 64-bit LBA packets. This is not a native xHCI/USB host-controller driver, and it cannot access a device that firmware does not expose after boot.

The filesystem implementation is lwext4, vendored from https://github.com/gkostka/lwext4, configured for EXT2 only. EXT3/EXT4-only implementation modules (including the upstream GPLv2-only extent and xattr source files) are not included. The copied lwext4 source/header files retain their upstream BSD-3-Clause notices. See `GameLoader/fs/lwext4/README.md` and `LICENSES/BSD-3-Clause.txt`. The rest of this repository remains under its existing GPL-3.0 license.

The EXT2 driver has a limited feature set and should not be trusted with valuable save data until its write paths and crash consistency have been audited and tested.

## Files

/boot/gameloader/games/*.bin
/boot/gameloader/saves/

Game files are copied from Games/*.bin. Current runtime mounts EXT2 and verifies the games directory. Directory enumeration, game loading, and handoff remain future work.

## Build

Requirements: NASM, Clang, LLD, LLVM objcopy, Make, e2fsprogs, util-linux, sudo, and QEMU.

    make -C GameLoader CC=clang LD=ld.lld OBJCOPY=llvm-objcopy
    make -C GameLoader test

Output: GameLoader/build/bios.img (64 MiB raw disk image).
