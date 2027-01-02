# USB

## What works

| Device | Notes |
|---|---|
| Flash drives, and other USB disks | They show up as `usb0:`, `usb1:`... |
| Keyboards | Also Num Lock and Caps Lock lights |
| Mice | Left and right button |
| Network cards | For cables. See [networking](networking.md). |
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
| `X86_64/xhci.c` | USB 3 controllers (xHCI) |
| `X86_64/ehci.c` | USB 2 controllers (EHCI) |
| `kernel/usb_controller.c` | What is the same for both |
| `kernel/usb.c` | Finds devices and hubs, and chooses a driver |
| `kernel/usb_disk.c` | Flash drives |
| `kernel/usb_input.c` | Keyboards and mice |
| `kernel/usb_network.c` | Network cards |
| `kernel/usb_keys.c` | Turns USB keys into the numbers of older keyboards |
| `kernel/drives.c` | Adds and removes drives |

A drive that was pulled out keeps its place in memory (about 1 KB), and everything that uses
it fails. So an old file can never end up on the next flash drive.

## Other ways considered

- **The oldest controllers (UHCI, OHCI):** two more drivers, for USB 1. Their BIOS often makes
  USB keyboards and mice look like PS/2 ones, which works.
- **Interrupts:** less work for the processor, but more that can go wrong. Asking is quick.

## Limits

- It was only tried in VMware and QEMU until now, not with real devices. VMware can't start from a
  flash drive, so there only the part after the loader was tried.
- The PC needs a USB 3 or USB 2 controller. Nearly all since about 2002 have one.
- On a USB 2 controller, USB 1 devices such as keyboards only work behind a USB 2 hub. Many
  PCs from 2009 to 2012 have one inside. This was only tried with a pretended controller.
  Without a hub, they only work if the BIOS makes them look like PS/2 ones.
- Flash drives need 512-byte sectors, and FAT16, FAT32 or exFAT. Btrfs and
  ext4 work too, and ones with NTFS can only be read.
- Writing big files to a flash drive can be slow, because it gets one sector at a time.
- No volume keys or extra buttons. Some gaming keyboards only send up to six
  keys at once.
- No printers, sound, cameras, phones, WiFi or Bluetooth.
