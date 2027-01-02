# Drives of Linux and Windows

## What it is for

Most PCs have a disk with Windows or Linux on it. Folf-OS can use those, so you can copy your
files from them.

| File system | Used by | |
| --- | --- | --- |
| ext4, ext3, ext2 | most kinds of Linux | read |
| NTFS | Windows | read |
| Btrfs | some kinds of Linux, such as Fedora and openSUSE | read and write |

## How it works

They are drives like all others: `hd1:`, `usb0:` and so on. Type `drives` to see which is which.
Everything that reads files works, also programs on them and the file explorer.

Nothing is ever written to ext4 and NTFS. Saving, renaming or deleting says "is read-only".

- **Table of functions** (`other_files.h`): each file system has functions for the next name in a
  folder, and for where a part of a file is. `fat.c` passes all reading on to them, and also
  changes if the file system has functions for that. So the rest of Folf-OS didn't have to change.
- **One file for each:** `ext4.c`, `ntfs.c` and `btrfs.c`. Changing Btrfs has three more.
- **Packed files:** NTFS and Btrfs can make files smaller. `unpack.c` and `unpack_zstd.c` unpack
  those. For zlib, it is the same code as for PNG pictures.
- **Btrfs subvolumes** and snapshots are shown as folders, all from the top of the drive.
  Fedora has its files in `root` and `home` there.
- **Checks:** Btrfs has checksums for its own lists, and a second copy of them on most disks.
  If one is damaged, the other is used.

### Changing Btrfs

Btrfs never writes over something that is still needed. A change goes to a free place, and then
what points there has to change too, up to the header. So after a power cut, the drive is as it was
before the last changes, and nothing has to be repaired.

- **Trees** (`btrfs_tree.c`): everything on the drive is an item in a tree. This adds, replaces and
  removes them, in copies of the old nodes that stay in memory.
- **Space** (`btrfs_space.c`): knows what is free, and counts who uses what, because snapshots share
  their files with others. It also keeps the checksums of files, and the list of free space that
  Linux wants.
- **Files** (`btrfs_write.c`): names, sizes and data. Small files go into the tree.
- **When it is saved:** a second after the last change, or every 5 seconds if it never stops. Also
  at shutdown, and when a Linux program asks for it with `fsync`. First all data is written,
  then the trees, and the header last.
- **If something is wrong:** everything since the last save is forgotten, and the drive can only be
  read from then on.
- **Two headers:** if the power goes off while the first one is written, the second one is used.
- **Snapshots:** a file in a normal one can be changed, and the others keep the old one. Read-only
  ones can't be changed.

## Other ways considered

- **Writing to NTFS:** a small mistake could damage a whole Windows disk, and Microsoft never said
  how everything in it works.
- **Writing each change to Btrfs at once:** then a change of one byte writes five nodes or more.
  Saving many together is much faster.
- **Letting Linux make the list of free space again:** that works, but not on newer drives with a
  "block group tree".
- **Following links:** they can go around in circles, or to another drive. So they are shown as
  small files that say where they go.

## Limits

- ext4 and NTFS can only be read. To change a file, copy it to another drive first.
- Changes to Btrfs of the last seconds are lost if the power goes off. So shut down before you
  unplug a drive.
- Some Btrfs drives can only be read: with quotas, on more than one disk, with files and lists
  mixed (only very small drives), with other checksums than CRC-32C, or if Linux has
  something to finish there first.
- Files that Folf-OS writes to Btrfs aren't packed. Packed ones are still read, and only the changed
  part gets unpacked.
- Subvolumes and snapshots can't be made or deleted, and links can only be deleted or renamed.
- New files belong to whoever the folder belongs to.
- If ext4 or NTFS wasn't shut down properly, the last changes can be missing, or a file can seem damaged.
  Linux and Windows fix that the next time they start. Windows also leaves it like that with
  "fast startup" or when it hibernates.
- Permissions are not checked. Everyone who uses Folf-OS can use all files there.
- Encrypted files can't be read, and disks with BitLocker or LUKS aren't found.
- On NTFS, files that Windows packed with "Compact OS", and OneDrive files that are only on the
  internet, can't be read.
- Btrfs on more than one disk isn't found, and also LVM and RAID of Linux.
- Btrfs also has checksums for the data in files. Those are written, but not checked.
- Logical partitions (in an extended one) aren't found. Newer PCs don't have those.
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

`tests/other_write_test.c` makes random changes to Btrfs, and compares everything with a copy in
memory. It turns the power off in the middle, and also changes damaged drives. With a drive as
argument, it leaves a list, so Linux can compare the files too. This was done with more than 100
drives: full ones, with snapshots, packed, and made with older options. `btrfs check` found nothing
wrong on any of them.
