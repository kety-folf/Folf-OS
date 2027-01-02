# Installing programs from Debian

`linux` downloads programs that were made for Debian 13, with everything they need. It is
a package of its own, so get it first:

```
pkg install linux
```

| Command | What it does |
|---|---|
| `linux install nano` | Installs a program. There can be several names. |
| `linux remove nano` | Removes it, and what only it needed |
| `linux update` | Updates everything that it installed |
| `linux list` | Shows what is installed |

The names are those on [packages.debian.org](https://packages.debian.org/trixie/). Only
admins can change programs. How well they run is in [linux.md](linux.md).

Version 1.1 needs Folf-OS 2.6 or newer, so type `update` first.

## Programs with the same name

Debian's programs have a folder of their own, `/usr/bin`, so `sort` and `find` can be there
twice. Which one runs depends on who starts it:

| Where | First | Then |
|---|---|---|
| The command line of Folf-OS | `/programs` | `/usr/bin` |
| Linux programs and scripts | `/usr/bin` | `/programs` |

Type the whole path to get the other one, like `/usr/bin/sort -u names.txt`. Commands of the
command line itself, such as `ls`, always come first there.

Version 1.0 put everything in `/programs`. `linux update` moves it.

## Why it is safe

- Debian signs its lists of packages, and the lists have the SHA-256 hash of every package.
  `linux` has Debian's public keys in it. It unpacks nothing until the signature and the
  hash are right. So the download itself doesn't need https.
- It refuses a list that is older than the last one.
- It never replaces or removes files that it didn't install itself. If something is in the
  way, it stops and says what.
- If the network is gone for a moment, it tries each download 6 times.
- If it is stopped in the middle, or the power goes out, do the same command again.

This says that a program comes from Debian. The program can still do everything that the
person who runs it can do.

## Where the files go

| On Debian | On Folf-OS |
|---|---|
| `/bin`, `/sbin`, `/usr/sbin`, `/usr/games` | `/usr/bin` |
| `/usr/lib/x86_64-linux-gnu`, `/usr/lib64` | `/lib` |
| `/usr/lib/terminfo`, `/usr/share/terminfo` | `/lib/terminfo` |
| Everything else | The same folder, like `/etc` and `/usr/share` |

Manuals, translations and files for `systemd` are left out. `/lib/debian` has the lists, and a
text file for each package with its version and its files.

Updates don't change files in `/etc` that are there already, because those are settings.

## Limits

- **Setup scripts don't run.** Most programs don't need theirs, but servers often do. `linux`
  adds a few names itself that these scripts would make, such as `pager` and `awk`. It also
  makes the lists that programs with windows need: file types, settings, kinds of pictures and
  modules. You see that as "Preparing".
- **Links become copies**, because the drive can't have links. This takes more room. If a big
  program has more than 8 links, only those in `/usr/bin` are made.
- Capital letters make no difference here. If two files have the same name otherwise, only
  the first one is used. If they are from two packages, `linux` tells you which one it leaves
  out. Only for programs in `/usr/bin` it stops instead.
- Files with names that aren't allowed are left out.
- Two packages can't both have a file with exactly the same name. This also counts for programs that
  you copied to `/usr/bin` or `/lib` yourself.
- Debian expects that small programs like `rm` and `sed` are always there, so its packages
  don't say that they need them. `linux` adds them for `git`, `make` and `bash`. If a script of
  another program says "not found", type `linux install coreutils findutils grep sed`.
  `tmux` needs `libc-bin` too: `linux install tmux libc-bin`.
- Files that a program made itself stay after removing it, like those that Python makes to
  start faster.
- Only what a package really needs is installed, not what Debian recommends with it.
- The computer needs about 192 MB of memory, because the list of packages is big. Big
  packages need more.
- Many small files take long: `git` and `python3` together have about 5,000, which took five
  minutes in a virtual machine. Folf-OS makes sure that each file is really on the disk.
- Programs with windows don't work, because there is no X11.

## How it works

| File in `programs/packages` | Job |
|---|---|
| `linux.c` | The commands |
| `linux/sources.c` | Downloads the lists and packages |
| `linux/trust.c` | Checks the signatures (RSA) and hashes |
| `linux/debian_keys.h` | The public keys of Debian |
| `linux/list.c` | Reads the list, and compares versions |
| `linux/plan.c` | Finds out what else is needed, and the order |
| `linux/xz.c` | Unpacks `.xz` files |
| `linux/tar.c` | Reads what is in a package |
| `linux/place.c` | Knows which folder is which |
| `linux/put.c` | Puts files on the disk, and removes them |
| `linux/setup.c` | Makes the lists that programs with windows need |
| `linux/installed.c` | Remembers what was installed |

The tests are in `tests/linux_packages_test.c`. They also stop the program after every single
change to the disk, and check that doing it again repairs everything.
