# Disks

Makes and deletes partitions, and formats them. A part of Folf-OS 2.7 and newer, in the menu of
the [desktop](desktop.md). Type `disks` to open it. On the text screen that only prints the list.

## How to use it

| To do this | With the mouse | With the keyboard |
|---|---|---|
| Show another disk | Click it at the top | Tab |
| Choose a partition or free space | Click it | Arrow keys |
| Make a partition in free space | **New** | N |
| Format a partition | **Format** | F |
| Delete a partition | **Delete** | D or Del |
| Erase the whole disk | **Erase disk** | E |
| Close | The X | Esc |

To use a new disk: **Erase disk**, then **New**. The drive works at once, without a restart.

| Choice | Meaning |
|---|---|
| MBR | A partition table for every computer: up to 4 partitions and 2 TB |
| GPT | For newer computers: up to 128 partitions, and any size |
| exFAT | No limit for the size of files. For newer systems |
| FAT32 | Works everywhere, with files up to 4 GB. Up to 512 MB it is FAT16. |

## What keeps your files safe

- You have to type `ERASE` before anything is lost.
- Only admins can change disks, or anyone in portable mode.
- The partition that Folf-OS runs from can't be changed, and its disk can't be erased. On
  exFAT that is also true for the [startup partition](files-and-installer.md#which-format-to-install-on).
- A drive with open files can't be changed.
- Nothing is changed if the partition table has mistakes. Then you can only erase the disk.
- A GPT is on the disk twice, and only one of them is written at a time. If the power goes off, the
  other one is complete.
- A new partition is added to the table after it is formatted, so a half-done one never shows up.

The kernel checks the rules, so they are the same for every program.

## How it works

| File | Job |
|---|---|
| `programs/built_in/disks.c` | The window |
| `programs/lib/disks.h` | What other programs can use too |
| `programs/lib/dialog.h` | The questions, also for the file explorer |
| `kernel/disk_call.c` | Checks the rules and does the work |
| `kernel/partition_table.c` | Reads and changes both kinds of table |
| `kernel/drives.c` | Adds and removes one drive while the others stay |
| `kernel/fat.c`, `exfat.c` | Make empty file systems |

If something still knows a drive that was formatted, everything it does there fails. It can't write
to the new one.

## Other ways considered

- **GParted:** it needs X11, and direct access to the disks, which programs for Linux don't get.
- **Commands like fdisk:** it is easy to choose the wrong disk there. The window shows what is on it.

## Limits

- Partitions can't be moved or made bigger or smaller.
- ext4, NTFS and Btrfs can't be made, only deleted.
- Logical partitions show as one that is called "Extended". Deleting that one deletes all of them.
- A deleted partition can't be brought back here. Its files stay on the disk until something else
  is written there.
- Formatting doesn't erase the old files completely. Programs that recover files may find them.
- Formatting a big and slow flash drive can take a minute, and can't be stopped.
- It was tested with Linux, which also checked every size, and not yet with Windows.

## Tests

`tests/disks_test.c` changes pretend disks, also broken ones, with the power going off after each
write. With a folder, it saves disks there, to check them with other systems.
`tests/disks_window_test.c` uses the window.
