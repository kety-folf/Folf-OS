# Starting with UEFI

## What it is for

Newer PCs often don't have a BIOS any more, only UEFI. The same boot disc and the
same installed disk start with both.

| | BIOS | UEFI |
|---|---|---|
| Starts | GRUB | Our own loader, `/EFI/BOOT/BOOTX64.EFI` |
| Menu | GRUB, then Folf-OS | Folf-OS |
| Text screen | By the video card | Drawn by Folf-OS (`kernel/text_screen.c`) |
| Another [size of the screen](settings.md#the-size-of-the-screen) | At once | After a restart |

**Switch Secure Boot off** in the settings of the PC. It only starts programs that
Microsoft signed.

## What the loader does

1. Read `/boot` from the drive it is on. If `/boot/disk.id` is there, Folf-OS is
   installed on it.
2. Choose the kernel, with the same rules as GRUB (see [updates.md](updates.md)): a new
   one is tried once, and only if that could be written down. If a kernel is damaged,
   the other one is used.
3. Switch the screen to the size in `/boot/screen.txt`, or else keep the
   one that UEFI uses. If that is very small or very big: 1024 x 768.
4. Tell UEFI that we don't need it any more. From here nothing of it is used.
5. Put the kernel in its place and go to 32-bit mode. Then start the kernel in the
   same way as GRUB does, with the same kind of list (multiboot2).

So the kernel has only one way in, and doesn't need to know much about UEFI. It knows
from the list that there already is a graphics mode, and then never asks the BIOS.

| File | Job |
|---|---|
| `uefi/loader.c` | The steps above |
| `uefi/disk.c` | Reads the drive, with the same FAT code as the kernel |
| `uefi/kernel_file.c` | Checks the kernel file, and where its parts go |
| `uefi/memory_map.c` | Which memory is free |
| `uefi/info.c` | Makes the list for the kernel |
| `uefi/enter.asm` | Goes to 32-bit mode and starts the kernel |
| `uefi/loader.ld` | Makes it a file that UEFI can start |
| `kernel/text_screen.c`, `font.c` | The text screen, drawn with our own letters |
| `tests/uefi_test.c` | Runs the whole loader in a pretend UEFI |

## Other ways considered

- **GRUB for UEFI:** is several times bigger, needs another package to build, and
  the kernel would still have to draw its own text.
- **The kernel as a UEFI program:** there would be two ways in, and two kinds of
  everything during startup.

## Limits

- Folf-OS only has drivers for IDE disks and PS/2 keyboards and mice. Most PCs without
  a BIOS have NVMe or SATA (AHCI) disks and USB keyboards. Folf-OS starts on those, but
  can't use them yet. In a virtual machine, choose an IDE disk.
- It was only tried in VMware until now.
- Only 64-bit UEFI.
- The screen must have 32-bit color in the order blue, green, red, which nearly all have.
