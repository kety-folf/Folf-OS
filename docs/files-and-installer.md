# Files, drives and installer

## What it is for

Folf-OS should keep files, install itself to a disk, and also run "portable"
from the boot disc without installing. Portable mode is only for testing, so it
may forget its files at shutdown, but it must detect other drives so a file can
be moved off it.

## How it works

- **File system:** FAT16 and FAT32, so Windows, Linux and GRUB can read the
  disks. One FAT implementation (`fat.c`) is used for every drive.
- **exFAT** (`exfat.c`), which most flash drives above 32 GB have. Reading and writing both
  work. Only what is different from FAT is in that file, so programs notice nothing.
- **Btrfs and ext4** can be read and changed, **NTFS** only read. See [other-drives.md](other-drives.md).
- **Portable mode:** files live on `ram:`, an 8 MB FAT16 drive in memory.
- **Other drives:** every partition found at boot that Folf-OS can read becomes `hd0:`, `hd1:`...
  Copy a file off with `cp notes.txt hd0:` or `mv notes.txt hd0:`.
- **Disk drivers:** IDE (ATA) disks on the two standard channels (`ata.c`), SATA disks
  (`ahci.c`) and NVMe disks (`nvme.c`). Up to 8 disks are used.
- **Flash drives** are `usb0:`, `usb1:`... and can come and go (see [usb.md](usb.md)).
- **Partitions** (`partitions.c`): both kinds of partition table, MBR and GPT. If the GPT at
  the start of a disk is damaged, its copy at the end is used.
- **Disk cache** (`disk_cache.c`): keeps up to 32 MB of what was read or written in
  memory, so that it is fast the next time. Everything you save still goes to the disk
  at once.
- **File explorer:** see [files.md](files.md).
- **Partitions and formatting:** see [disks.md](disks.md).
- **Commands:** `help ls cat write rm mkdir cd cp mv ln chmod chown drives clear reboot`.
- **Installer:** lists disks with sizes, warns that the whole disk is erased,
  and only continues after `ERASE` is typed. Copies Folf-OS, GRUB and
  the [UEFI loader](uefi.md).
- **Installed disk:** GRUB in the first 1 MB, then the partitions below. GRUB starts the
  kernel with the option `installed`, which skips the menu and opens that drive.

## Which format to install on

The installer asks, if the disk has at least 256 MB.

| | Btrfs | exFAT | FAT |
|---|---|---|---|
| Biggest file | The whole drive | The whole drive | 4 GB |
| [Links, owners and permissions](accounts.md#ext4-and-btrfs) | Yes | No | No |
| After a power cut | As it was a few seconds before | May need a check | May need a check |
| Others that can read it | Linux | Windows, macOS and Linux | Everything |
| Partitions | 64 MB of FAT for starting, and Btrfs for the rest | The same, with exFAT | One |

Btrfs is best for programs of Linux, because many of them expect links and permissions.

UEFI can only start from FAT, and GRUB uses the same files. So on Btrfs and exFAT a small startup
partition has the kernels, GRUB's settings, the [UEFI loader](uefi.md) and the size of the
screen. Programs, accounts and your files are on the big one, which is `hd0:`.

- The startup partition has no name while Folf-OS runs from that disk, so nobody can
  change it by mistake. [Disks](disks.md) shows it as `boot`, and can't change it either.
- Both partitions have the same secret ID in `/boot/disk.id`, and are only used together
  if they are on the same disk (`startup_drive.c`).
- On disks of 16 GB or more, the startup partition has 520 MB. Then it is FAT32, which is
  what UEFI promises to read on hard disks.
- A disk that was installed before version 2.7 stays as it is, also after an update. To
  change to another format, install again.

### On Btrfs

- `btrfs_format.c` makes the empty drive. Linux can use it too, also to make snapshots. It has no
  subvolumes at first.
- The lists of files are there twice, so one bad place on the disk doesn't lose them. Files are there
  once.
- Your home folder belongs to your account, and only you can open it (`rwx------`). If you use the disk
  in a Linux PC, that is also true there for others who aren't `root`.
- If a deleted account is made again with the same name, it gets its old home folder. But files in it
  still belong to the old number, so an admin has to use `chown` for them.
- Changes of the last seconds are lost if the power goes off. Accounts are saved at once.

## Other ways considered

- A home-made file system: simpler, but no other OS could read the files, so
  moving a file off would be pointless.
- ext2: Linux only, and more work than FAT.

## Limits

- SATA disks must be in AHCI mode. If the BIOS is set to RAID, Intel RST or Optane, they
  aren't found, and NVMe disks may be hidden too. Windows may need a change before it
  starts again in AHCI mode, so look that up first if it is on the same PC.
- Names can have up to 255 characters, and a whole path too. They can't have
  `" * : < > ? \ |`, or end with a dot or space, because other systems refuse
  that on these drives.
- Only English letters, numbers and symbols work in new names. In names from other
  systems, other letters are shown as `?`.
- Capital letters are kept, but they don't make another name: `Notes.txt` and
  `notes.txt` are the same file.
- Disks must have 512-byte sectors, or say that they do. FAT12 is
  not supported.
- On FAT drives a file can have up to 4 GB. On exFAT it can fill the drive.
- A Linux program that leaves a gap in a file has to wait until it is filled with zeros.
- exFAT files that were made on Linux can show another time, because Linux saves it without the
  time zone of the PC.
- Folf-OS can't be installed on ext4, NTFS or Btrfs.
- The installer always makes an MBR partition table, so at most 2 TB of a disk is used.
- A disk that was installed before version 1.7 only starts with a BIOS, or Legacy Boot
  (CSM) on newer PCs. For UEFI, install again (see [uefi.md](uefi.md)).
- Installing always erases the disk. To move to a newer Folf-OS, use `update`
  instead (see [updates.md](updates.md)).
- Files have the date of their last change, from the clock of the PC, in steps of two
  seconds. `ls` shows it. Files from before version 1.9 say 1 January 1980. The last time
  that a file was read isn't kept.

## Long names

FAT was made for names like `NOTES.TXT`: 8 letters, a dot and 3 letters. A longer
name, or one with capital letters, is stored in the same way as Windows does it:

1. The long name, in pieces of 13 characters, starting with the last piece.
2. A short name that isn't used yet, such as `MYHOLI~1.TEX`. Old systems only see
   this one. You can use it here too, but `ls` always shows the long name.

The short name is written last, and the pieces only count once it is there. So if
the power goes off, the file is either complete or not there, as with other files.

Type names with spaces in quotes: `cat "My long note.text"`.

## Rules that protect files

- `cp` and `mv` never overwrite a file, and `mv` only deletes the original once
  the copy is complete, and if nothing changed it meanwhile. Ctrl+C stops both.
- A file appears in its folder only after all its data is written. If the drive
  fills up, the partial copy is removed.
- Damaged disks give an error; they must not hang or crash the kernel.
- A drive says when it is being changed, with its "dirty" flag. See below.

## The dirty flag

FAT and exFAT have no journal. Instead, one bit at the start of the drive says that tables or folders are
being changed. If the power goes off then, the bit stays, and Windows and Linux know that the
drive needs a check.

- It is set, and really on the disk, before the first change (`fat_set_dirty`, `exfat_set_dirty`).
- It is cleared one to two seconds after the last change, and at shutdown (`clean_drives.c`). Not
  while a file is being written, and not if something couldn't be written. So wait two seconds
  before you pull out a flash drive.
- If it was set already when Folf-OS found the drive, it stays until the drive
  [was checked](disks.md#checking-a-drive). The one that Folf-OS runs from is checked when it starts.
  You can use other drives meanwhile.
- New data in the same place of a file doesn't count, because that can't damage the drive.

## Steps

1. [x] FAT file system, tested on the build machine (`make test`)
2. [x] RAM drive, disk driver, drive detection and commands
3. [x] Installer and boot menu
