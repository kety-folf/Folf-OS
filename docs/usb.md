# USB

## What works

| Device | Notes |
|---|---|
| Flash drives, and other USB disks | They show up as `usb0:`, `usb1:`... |
| Keyboards | Also Num Lock and Caps Lock lights |
| Mice | Left and right button |
| Hubs | Up to 5 behind each other |

Plug things in or pull them out whenever you like. Type `usb` to see what is plugged in.

Folf-OS can also be installed on a flash drive and start from it. **Installing erases it.**

## Before you pull out a flash drive

Wait until copying is done. Everything is written at once, so nothing else is needed.

If you pull one out too early, the file that was being copied is damaged, but Folf-OS keeps
running. A program that still has a file open on it gets an error. This is also the case if
you plug the same one in again, so open the file again.

## How it works

Nothing uses interrupts. The timer asks the controller for news 1000 times a second. A task
called `usb` looks for new devices 5 times a second.

| File | Job |
|---|---|
| `X86_64/xhci.c` | The USB controller |
| `kernel/usb.c` | Finds devices and hubs, and chooses a driver |
| `kernel/usb_disk.c` | Flash drives |
| `kernel/usb_input.c` | Keyboards and mice |
| `kernel/usb_keys.c` | Turns USB keys into the numbers of older keyboards |
| `kernel/drives.c` | Adds and removes drives |

A drive that was pulled out keeps its place in memory (about 1 KB), and everything that uses
it fails. So an old file can never end up on the next flash drive.

## Other ways considered

- **Older controllers (UHCI, OHCI, EHCI):** three more drivers, for PCs from before about
  2012. Their BIOS often makes USB keyboards and mice look like PS/2 ones, which works.
- **Interrupts:** less work for the processor, but more that can go wrong. Asking is quick.

## Limits

- It was only tried in VMware until now, not with real devices. VMware can't start from a
  flash drive, so there only the part after the loader was tried.
- Only USB 3 controllers (xHCI), which nearly all PCs since about 2012 have. Slower devices
  work on them too.
- Flash drives need FAT16 or FAT32, and 512-byte sectors. New ones above 32 GB are
  often exFAT, and then `drives` says "no FAT partition".
- Writing big files to a flash drive can be slow, because it gets one sector at a time.
- No volume keys, mouse wheels or extra buttons. Some gaming keyboards only send up to six
  keys at once.
- No printers, sound, cameras, phones, WiFi or Bluetooth.
