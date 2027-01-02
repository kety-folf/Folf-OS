# Drives of Linux and Windows

## What it is for

Most PCs have a disk with Windows or Linux on it. Folf-OS can use those, so you can copy your
files from them.

| File system | Used by | |
| --- | --- | --- |
| ext4, ext3, ext2 | most kinds of Linux | read and write |
| NTFS | Windows | read |
| Btrfs | some kinds of Linux, such as Fedora and openSUSE | read and write |

## How it works

They are drives like all others: `hd1:`, `usb0:` and so on. Type `drives` to see which is which.
Everything that reads files works, also programs on them and the file explorer.

Nothing is ever written to NTFS. Saving, renaming or deleting says "is read-only".

- **Table of functions** (`other_files.h`): each file system has functions for the next name in a
  folder, and for where a part of a file is. `fat.c` passes all reading on to them, and also
  changes if the file system has functions for that. So the rest of Folf-OS didn't have to change.
- **One file for each:** `ext4.c`, `ntfs.c` and `btrfs.c`. Changing ext4 has six more, and
  Btrfs three.
- **Packed files:** NTFS and Btrfs can make files smaller. `unpack.c` and `unpack_zstd.c` unpack
  those. For zlib, it is the same code as for PNG pictures.
- **Btrfs subvolumes** and snapshots are shown as folders, all from the top of the drive.
  Fedora has its files in `root` and `home` there.
- **Checks:** Btrfs has checksums for its own lists, and a second copy of them on most disks.
  If one is damaged, the other is used.

### Links

ext4 and Btrfs can have links: small files with the path of something else. Opening one opens that.

| Command | What it does |
| --- | --- |
| `ln -s photos/cat.png cat` | Make a link. The path is from the folder that the link is in |
| `ln a.txt b.txt` | Give a file a second name. It is gone when the last name is deleted |

- **One place** (`location.c`) follows links, so permissions always count for the real file. After
  40 links in one path it stops, because they may lead to each other.
- Links stay on their own drive. One that starts with `/` is from the top of that drive, so most
  links in a Btrfs subvolume of Fedora with such a path lead nowhere.
- Deleting, moving and renaming is about the link itself. Programs see a link as a file, never as
  a folder, so deleting a folder can't delete what its links lead to.
- On NTFS, links are still shown as small files that say where they go.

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

### Changing ext4

ext4 has a fixed place for most things, so a change writes over the old one. To keep that safe, it
has a journal: everything that changes is written there first, and then to its real place. After a
power cut, either all of it is done again, or nothing of it counts.

- **Journal** (`ext4_journal.c`): also finishes what Linux couldn't, if the power went off there.
  It is empty again after each save, so Linux has nothing to finish.
- **Blocks** (`ext4_blocks.c`): what was read or changed stays in memory until it is saved.
- **Space** (`ext4_space.c`): which blocks and inodes are free. What gets free can only be used
  again after the next save.
- **Where files are** (`ext4_map.c`): the "extents" of ext4, and the lists of ext2 and ext3.
- **Names** (`ext4_names.c`): big folders have an index, which is sorted by a hash of the names. New
  names go to the right place in it, because Linux only looks there.
- **Files** (`ext4_write.c`): names, sizes and data. A file without a name is in a list on the
  drive, so its space gets free after a power cut.
- **When it is saved**, and what happens if something is wrong, is the same as with Btrfs.

## Other ways considered

- **Writing to ext4 without the journal:** simpler, but then each power cut can leave a drive that
  has to be repaired.
- **Also putting the data of files in the journal:** then everything is written twice. Linux doesn't
  do that either, unless you ask for it.

- **Writing to NTFS:** a small mistake could damage a whole Windows disk, and Microsoft never said
  how everything in it works.
- **Writing each change to Btrfs at once:** then a change of one byte writes five nodes or more.
  Saving many together is much faster.
- **Letting Linux make the list of free space again:** that works, but not on newer drives with a
  "block group tree".
- **Following links in the file system itself:** then code that checks permissions or deletes
  something could get another file than it asked for.

## Limits

- NTFS can only be read. To change a file, copy it to another drive first.
- Changes to Btrfs and ext4 of the last seconds are lost if the power goes off. So shut down before you
  unplug a drive.
- Some Btrfs drives can only be read: with quotas, on more than one disk, with files and lists
  mixed (only very small drives), with other checksums than CRC-32C, or if Linux has
  something to finish there first.
- Some ext4 drives can only be read: with quotas, encryption, very small files in the inode, names
  where capital letters don't matter, or if Linux found errors. Also if the power went off while
  Linux used "fast commits".
- If the power goes off while a part of a file is written over on ext4, that part can be old or new.
  Names, sizes and new files are always complete.
- ext2 has no journal. After a power cut, `e2fsck` of Linux has to check it, and Folf-OS only reads it
  until then.
- New big folders on ext4 don't get an index, which makes them slower in Linux.
- Files that Folf-OS writes to Btrfs aren't packed. Packed ones are still read, and only the changed
  part gets unpacked.
- Subvolumes and snapshots can't be made or deleted.
- Programs never run as the owner of their file (setuid), and lists of extra permissions (ACLs) don't
  count.
- If NTFS wasn't shut down properly, the last changes can be missing, or a file can seem damaged.
  Windows fixes that the next time it starts. It also leaves it like that with
  "fast startup" or when it hibernates.
- On NTFS, permissions are not checked. Everyone who uses Folf-OS can read all files there.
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

`tests/other_write_test.c` makes random changes to Btrfs, ext4 and ext3, and compares everything with a copy in
memory. It turns the power off in the middle, and also changes damaged drives. With a drive as
argument, it leaves a list, so Linux can compare the files too. This was done with more than 100
drives: full ones, with snapshots, packed, and made with older options. `btrfs check` found nothing
wrong on any of them.

The same was done with ext4, ext3 and ext2: different sizes of blocks, full drives, thousands of
names in one folder, and drives that Linux was still using when they were copied. `e2fsck` found
nothing wrong either. Links, second names, owners and permissions were part of all this. The power was also turned off in the middle, and then Linux finished the
journal that Folf-OS left.

`tests/linux_test.c` does the same random things with links, owners and permissions here and on
Linux itself, and every answer has to be the same.
