# Memory and crashes

## Using memory

```c
struct Thing* thing = memory_alloc(sizeof(struct Thing)); // NULL if there isn't enough
memory_free(thing);
```

Memory starts filled with zeros. For whole 4 KB pages, use `pages_alloc` and
`pages_free`. Neither can be used in interrupt handlers. The `memory` command
shows how much is in use.

| File | Job |
|---|---|
| `kernel/pages.c` | Hands out 4 KB pages, from the list of RAM that GRUB or the [UEFI loader](uefi.md) gives us |
| `kernel/memory.c` | Hands out pieces of any size |
| `X86_64/paging.c` | Protects memory that must not be used |
| `X86_64/picture_memory.c` | Makes single pages look as if they were in a row, for big pictures |

The kernel often needs several pages in a row. So programs get single pages from the end of the
memory, and the free ones at the start stay together.

## When programs share memory

Two programs can have the same page in two cases, and neither of them notices:

- **After `fork`**, the copy of a program has all pages of the first one.
- **Programs that load the same file**, which is usually a library, get the same pages of it. The
  file isn't kept open. When something changes or replaces it, programs that run keep what they
  have, and the next one gets the new file.

The processor isn't allowed to write to such a page. When a program tries, the kernel gives it its
own copy, and the program goes on. `pages.c` counts how many programs have a page after `fork`, and
`shared_memory.c` does that for files.

When the memory is full, a program that wants more gets an error, unless there is a swap file.

## The swap file

With a swap file, pages that programs haven't used for a while go to the disk, and come back when
they are needed. Programs can then use more memory than the computer has, but a disk is much
slower. It is off until an admin switches it on, in [Settings](settings.md) or with a command:

| Command | |
|---|---|
| `swap` | Show how big it is, and how much is used |
| `swap on` | Make one that is as big as the memory: at least 512 MB and at most 4 GB, if it fits |
| `swap on 2G` | Make one of this size, such as `512M` or `2G`. The least is `64M`, and the most `16G`. |
| `swap off` | Bring everything back, and delete the file |

The file is `/swapfile` on the drive of Folf-OS, and it stays on after a restart. `swap off` needs
enough free memory for what is in it. Otherwise it stays on, and you can close some programs first.

- Nothing can change, rename or delete the file while it is on.
- It has parts of the memory of programs, which could be a password. They aren't encrypted, and
  they are still there after a restart. On Btrfs and ext4, only admins can read the file, and on the
  drive that Folf-OS runs from, that is always so.
- It can't be on a USB drive, and portable mode has none.
- Only programs and their libraries go there. The kernel, pictures of windows, what was read from
  disks, and memory that programs share on purpose always stay.
- If the disk can't read a page back, the program that needs it ends.

Programs leave 4 MB free while there is a swap file, so the kernel has some when it needs it. To
find pages that aren't used, `user_memory.c` goes through all programs in turn, like the hand of a
clock. The processor marks each page that is used. The hand removes that mark, and takes the page
if the mark is still missing the next time. 16 pages leave together, and come back together. A
page that several programs loaded leaves when none of them uses it, and there is one copy of it in
the file.

The sectors of the file are used directly, and not with the file system. So a page can come back in
the middle of anything, even while a file is saved. Only the drivers of disks can't wait for that:
`disk_cache.c` first brings back what they are going to use, and holds it there.

| File | Job |
|---|---|
| `X86_64/user_memory.c` | Decides which pages leave, and brings them back |
| `kernel/swap.c` | The places in the file, and which are used |
| `kernel/swap_file.c` | Makes the file, and finds where it is on the disk |
| `kernel/swap_call.c` | The command, and the calls for Settings |

## When something goes wrong

A mistake in the kernel shows a red screen with the problem, the function it
happened in and what called it. Any key restarts the computer. Type `crash` for
ways to try it.

These are noticed:

- CPU exceptions, such as dividing by zero or using a bad address
- using a NULL pointer
- running out of stack space
- changing the kernel's code or constants
- freeing memory twice, or writing past the end of it (noticed when it is freed)

To stop with a message when the kernel finds a problem itself, call
`crash("What went wrong")`.

| File | Job |
|---|---|
| `X86_64/boot/exceptions.asm` | Saves the registers |
| `X86_64/crash.c` | Shows the screen |
| `X86_64/gdt.c` | Sets up a spare stack, for when the normal one is full |

## Limits

- At most 511 GB of RAM is used, and one program can use 64 GB of it.
- The list of pages above 3 GB is itself in the first 3 GB. If there is no room for it,
  Folf-OS only uses the first 3 GB.
- Folf-OS needs at least 16 MB, mostly for the 8 MB `ram:` drive. The desktop needs 24 MB,
  or 32 MB for a screen of 1920 by 1080.
- A mistake in the kernel stops everything. A mistake in a program only stops
  that program (see [programs.md](programs.md)).
