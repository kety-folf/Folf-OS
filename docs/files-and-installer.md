# Files, drives and installer

## What it is for

Folf-OS should keep files, install itself to a disk, and also run "portable"
from the boot disc without installing. Portable mode is only for testing, so it
may forget its files at shutdown, but it must detect other drives so a file can
be moved off it.

## How it works

- **File system:** FAT16 and FAT32, so Windows, Linux and GRUB can read the
  disks. One FAT implementation is used for every drive.
- **Portable mode:** files live on `ram:`, an 8 MB FAT16 drive in memory.
- **Other drives:** every FAT partition found at boot becomes `hd0:`, `hd1:`...
  Copy a file off with `cp notes.txt hd0:` or `mv notes.txt hd0:`.
- **Disk driver:** IDE (ATA) disks on the two standard channels.
- **Commands:** `help ls cat write rm mkdir cd cp mv drives clear reboot`.
- **Installer:** lists disks with sizes, warns that the whole disk is erased,
  and only continues after `ERASE` is typed. Copies Folf-OS and GRUB.
- **Installed disk:** GRUB in the first 1 MB, then one FAT partition with the
  kernel at `/boot/kernel.a` (and `kernel.b` after an update). GRUB starts it with the option `installed`, which
  skips the menu and opens that drive.

## Other ways considered

- A home-made file system: simpler, but no other OS could read the files, so
  moving a file off would be pointless.
- ext2: Linux only, and more work than FAT.

## Limits

- No USB, SATA (AHCI) or NVMe drivers, so those drives are not detected.
- New names are 8.3 (`notes.txt`). Long names from other systems can be read,
  copied from and deleted, but not created.
- Disks must use an MBR partition table (or none), with 512-byte sectors.
  FAT12, exFAT, NTFS and GPT are not supported.
- Starting an installed disk needs a BIOS, or Legacy Boot (CSM) on newer PCs.
- Installing always erases the disk. To move to a newer Folf-OS, use `update`
  instead (see [updates.md](updates.md)).
- There is no clock, so files are dated 1 January 1980.

## Rules that protect files

- `cp` and `mv` never overwrite a file, and `mv` only deletes the original once
  the copy is complete.
- A file appears in its folder only after all its data is written. If the drive
  fills up, the partial copy is removed.
- Damaged disks give an error; they must not hang or crash the kernel.

## Steps

1. [x] FAT file system, tested on the build machine (`make test`)
2. [x] RAM drive, disk driver, drive detection and commands
3. [x] Installer and boot menu
