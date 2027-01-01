# Updating Folf-OS

An installed Folf-OS can replace itself with a newer version. Files, accounts
and programs stay.

| Command | What it does |
|---|---|
| `update` | Looks for a newer version, and asks before installing it |
| `update back` | Starts the last version again |

Both only prepare it: type `reboot` to start the other version. Only admins can
update, but anyone can log in to keep the new version.

## What if the new version doesn't work?

The disk has room for two versions, and an update only changes the one that isn't
running. GRUB tries the new one **once**. When someone logs in, the disk, screen
and keyboard clearly work, and it becomes the normal one. If it crashes or hangs
before that, restart the computer, and the old one is back.

The same goes if the power fails during an update: there is always a complete
version to start.

## Why it is safe

It uses the same key as the packages (see [packages.md](packages.md)). Folf-OS
only accepts a version that is signed with it, has the right SHA-256 hash, and
has a higher number than its own.

## Offering a new version

1. Raise `SYSTEM_NUMBER` and `SYSTEM_VERSION` in `src/intf/version.h`.
2. Build Folf-OS, and **test it**. Also try the update itself, from your own
   server (see `/pkgsite.txt` in [packages.md](packages.md)).
3. Run `python tools/packages.py system <site folder> "What is new"`.
4. Put the site folder on the web, as for packages.

The tool refuses a build with the wrong number or without your key.

### Skipping versions

An update is all of Folf-OS, not only the changes, and the site only offers the
newest version. So someone who is a few versions behind goes straight to the
newest one. To keep that working:

- **Read all older files.** If you change how something is stored, such as the
  accounts, the new version must still read the files of every older version, not
  only the last one.
- **Don't convert files before someone has logged in.** Until then the old
  version may have to start again, and it can't read the new kind.
- **Keep the format of `system.txt`.** Older versions refuse anything they don't
  know, so they could never update again.

## How it works

| File | Job |
|---|---|
| `/boot/kernel.a`, `/boot/kernel.b` | The two versions, on the installed disk |
| `/boot/state.env` | Which one is good, and which one to try |
| `targets/x86_64/installed.cfg` | What GRUB does with those |
| `uefi/loader.c` | The same with UEFI |
| `kernel/boot_state.c` | Changes them safely |
| `kernel/system_update.c` | The `update` command |
| `kernel/system_version.c` | Reads the signed file about the newest version |

`state.env` is one sector, which a disk writes completely or not at all. So
changing it is a single step.

## Limits

- Only Folf-OS itself is replaced: not GRUB or the
  [UEFI loader](uefi.md), and not the programs that came with
  it. Offer those as packages.
- A version that breaks something after logging in is kept. Use `update back`.
- Versions from before 1.0 can't update. Install 1.0 from the disc first.
- If the power fails during a download, the space of the unfinished file (up to
  the size of Folf-OS, about 200 KB) stays in use.
