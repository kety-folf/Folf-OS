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

## When programs share memory

Two programs can have the same page in two cases, and neither of them notices:

- **After `fork`**, the copy of a program has all pages of the first one.
- **Programs that load the same file**, which is usually a library, get the same pages of it. The
  file isn't kept open. When something changes or replaces it, programs that run keep what they
  have, and the next one gets the new file.

The processor isn't allowed to write to such a page. When a program tries, the kernel gives it its
own copy, and the program goes on. `pages.c` counts how many programs have a page after `fork`, and
`shared_memory.c` does that for files.

There is no swap file. When the memory is full, a program that wants more gets an error.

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

- At most 512 GB of RAM is used, and one program can use 64 GB of it.
- The list of pages above 3 GB is itself in the first 3 GB. If there is no room for it,
  Folf-OS only uses the first 3 GB.
- Folf-OS needs at least 16 MB, mostly for the 8 MB `ram:` drive. The desktop needs 24 MB,
  or 32 MB for a screen of 1920 by 1080.
- A mistake in the kernel stops everything. A mistake in a program only stops
  that program (see [programs.md](programs.md)).
