# Drives of Linux and Windows

## What it is for

Most PCs have a disk with Windows or Linux on it. Folf-OS can read those, so you can copy your
files from them.

| File system | Used by |
| --- | --- |
| ext4, ext3, ext2 | most kinds of Linux |
| NTFS | Windows |
| Btrfs | some kinds of Linux, such as Fedora and openSUSE |

## How it works

They are drives like all others: `hd1:`, `usb0:` and so on. Type `drives` to see which is which.
Everything that reads files works, also programs on them and the file explorer.

Nothing is ever written to them. Saving, renaming or deleting says "is read-only".

- **Table of functions** (`other_files.h`): each file system has functions for the next name in a
  folder, and for where a part of a file is. `fat.c` passes all reading on to them, and refuses
  all writing. So the rest of Folf-OS didn't have to change.
- **One file for each:** `ext4.c`, `ntfs.c` and `btrfs.c`.
- **Packed files:** NTFS and Btrfs can make files smaller. `unpack.c` and `unpack_zstd.c` unpack
  those. For zlib, it is the same code as for PNG pictures.
- **Btrfs subvolumes** and snapshots are shown as folders, all from the top of the drive.
  Fedora has its files in `root` and `home` there.
- **Checks:** Btrfs has checksums for its own lists, and a second copy of them on most disks.
  If one is damaged, the other is used.

## Other ways considered

- **Also writing:** a small mistake could damage a whole Windows or Linux disk. These file
  systems also keep a journal or many trees up to date, which is much more work than reading.
- **Following links:** they can go around in circles, or to another drive. So they are shown as
  small files that say where they go.

## Limits

- Only reading. To change a file, copy it to another drive first.
- If the PC wasn't shut down properly, the last changes can be missing, or a file can seem damaged.
  Linux and Windows fix that the next time they start. Windows also leaves it like that with
  "fast startup" or when it hibernates.
- Permissions are not checked. Everyone who uses Folf-OS can read all files there.
- Encrypted files can't be read, and disks with BitLocker or LUKS aren't found.
- On NTFS, files that Windows packed with "Compact OS", and OneDrive files that are only on the
  internet, can't be read.
- Btrfs on more than one disk isn't found, and also LVM and RAID of Linux.
- Btrfs also has checksums for the data in files. Those are not checked.
- Logical partitions (in an extended one) aren't found. Newer PCs don't have those.
- Files of 4 GB or more can't be opened or copied.
- Names that are only different in capital letters both show. Opening one takes the exact name if
  there is one.
- Dates are in UTC, so they can be some hours different from Linux and Windows.
- Devices, sockets and pipes of Linux aren't shown.
- It was tested with drives made by Linux, also the NTFS ones, and not yet with a disk from a real
  Windows PC.

## Tests

`tests/other_test.c` reads small drives in `tests/drives`, and compares every file with a list
from Linux. It also damages them in many places, which must never crash anything.
`tests/drives/make.py` made them.
