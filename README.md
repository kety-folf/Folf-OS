# Folf-OS

my attempt to make a OS in C

to compile run 
```
make build-x86_64
```

this needs Linux (WSL works) or the Docker image in `buildenv`. On Debian or Ubuntu:
```
sudo apt install gcc make nasm grub-pc-bin grub-common xorriso mtools
```

boot `dist/x86_64/kernel.iso` in a virtual machine (use an IDE, SATA, NVMe or USB disk and an Intel, Realtek or USB network card), then choose to run
portable or install. **Installing erases the whole disk.** It starts with a BIOS and with UEFI (switch Secure Boot off),
see [docs/uefi.md](docs/uefi.md).

to test the file system, network, memory, program and account code on your computer run
```
make test
```

type `help` in the OS for a list of commands. When running portable, files on `ram:` are lost at shutdown,
copy them to another drive to keep them (`cp notes.txt hd0:`).
More in [docs/files-and-installer.md](docs/files-and-installer.md), [docs/files.md](docs/files.md), [docs/editor.md](docs/editor.md), [docs/computer.md](docs/computer.md), [docs/networking.md](docs/networking.md), [docs/memory-and-crashes.md](docs/memory-and-crashes.md), [docs/programs.md](docs/programs.md), [docs/accounts.md](docs/accounts.md), [docs/packages.md](docs/packages.md), [docs/games.md](docs/games.md), [docs/sound.md](docs/sound.md), [docs/updates.md](docs/updates.md), [docs/desktop.md](docs/desktop.md), [docs/settings.md](docs/settings.md), [docs/uefi.md](docs/uefi.md), [docs/usb.md](docs/usb.md), [docs/other-drives.md](docs/other-drives.md), [docs/disks.md](docs/disks.md), [docs/linux.md](docs/linux.md), [docs/linux-packages.md](docs/linux-packages.md), [docs/x11.md](docs/x11.md), [docs/browser.md](docs/browser.md), [docs/fluffchat.md](docs/fluffchat.md), [docs/services.md](docs/services.md) and [docs/multitasking.md](docs/multitasking.md)

made from following this repo 
https://github.com/davidcallanan/os-series
and these videos 
https://www.youtube.com/watch?v=FkrpUaGThTQ
https://www.youtube.com/watch?v=wz9CZBeXR6U
