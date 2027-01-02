# Linux programs

Folf-OS can run many programs that were made for 64-bit Linux. Nothing is
emulated: the CPU and the kind of file are the same, and Folf-OS answers what the
program asks of Linux.

The easiest way to get some is [`linux install`](linux-packages.md), which downloads programs
from Debian with everything they need. The rest of this page is for your own programs, and for
those from other places.

## Making one

On Linux or WSL, with a normal compiler:

```
gcc -O2 -static-pie hello.c -o hello
```

This puts everything in one file, so it also works without shared libraries.
Then get `hello` to Folf-OS, for example with `get` or on another drive, and type
its name. [hello.c](../examples/linux/hello.c) is an example. The same file runs on
both systems.

| Option | Why |
|---|---|
| `-static` | Everything is in one file. |
| `-pie` | The program can be put at any address. Without it, there is less room: see [Programs with a fixed address](#programs-with-a-fixed-address). |

With `musl-gcc` instead of `gcc` the files should be a lot smaller, but that isn't
tested yet.

## Programs with a fixed address

Some programs, such as Python from Debian, can only be at the address 4 MB. Folf-OS keeps
memory free there: 64 MB, or a quarter of the memory if the computer has less than 256 MB.
A program that needs more, or another low address, can't start. With less than 64 MB in the
computer, none of them can. `file` says "executable"
for these, and "pie executable" or "static-pie linked" for the others.

## Shared libraries

Most Linux programs need other files: the C library, and often more. Folf-OS doesn't
come with them, but you can add them:

1. On Linux, `ldd` lists what a program needs:

   ```
   ldd /usr/bin/sort
   ```

2. Copy those files to the folder `/lib` on the drive with Folf-OS, without folders
   in it. Use the names on the left, such as `libc.so.6`, and also
   `ld-linux-x86-64.so.2`, the loader. `linux-vdso.so.1` is not a file, so skip it.
   Only admins can change `/lib`.
3. Type the name of the program, as usual.

Take all of them from the same Linux system, because the loader and the C library
must fit together. The C library and the loader of Debian 13 are 2.2 MB.

Programs look for libraries in several folders. All of these are `/lib` here:
`/lib64`, `/usr/lib64`, `/lib/x86_64-linux-gnu` and `/usr/lib/x86_64-linux-gnu`.

Every program gets its own copy in memory. Folf-OS remembers what it read from the
disk, so only the first start takes long.

## Shells and scripts

Shells from Linux work, for example `dash`, the `/bin/sh` of Debian. Copy it to
`/usr/bin` as `sh`, and its libraries to `/lib`:

```
sh
for i in 1 2 3; do echo $i; done | sort -r
```

Also copy the small programs that scripts use, such as `cat` and `mkdir`: each one is
a file of its own. `/bin`, `/sbin`, `/usr/sbin`, `/usr/games` and `/usr/local/bin` all mean
`/usr/bin` here, so scripts that start with `#!/bin/sh` or `#!/usr/bin/env` run if you type
their name. What isn't in `/usr/bin` can also be in `/programs`.

Some programs have the same name as one of Folf-OS, such as `sort` and `find`. Linux programs
and scripts take the one in `/usr/bin` first, and the command line the one in `/programs`.
Programs of Folf-OS and of Linux can start each other and use the same pipes.

## Programs that use the whole screen

Editors and menus work too, also when the size of the window changes. They look up how
the screen works in a small file, so copy that as well. On Debian it is
`/lib/terminfo/l/linux`, and on Folf-OS it must be at the same place:

```
mkdir /lib/terminfo
mkdir /lib/terminfo/l
```

`vim.tiny` starts like the old `vi`, where the arrow keys end typing. `vim.tiny -N`
is easier.

## The network

Linux programs can use the network, also as a server, and talk to each other on the same
computer. Programs from older Linux systems need two more libraries for names like `example.com`:
`libnss_dns.so.2` and `libresolv.so.2`.

Programs such as `wget` check who a server is with a list of certificates. Folf-OS has
the list of Mozilla, and programs find it where they expect it, for example at
`/etc/ssl/certs/ca-certificates.crt`, or under a hash in that folder. It is a part of the kernel file, so `update` can
bring a newer one. To trust others, make a file there yourself: then programs get that
one instead. The list is in [src/data](../src/data/certificates.pem), with its license.

The clock of the PC must be right, because certificates are only valid for some time.

## Programs that were tried

| Program | Result |
|---|---|
| `cat`, `date`, `grep`, `head`, `ls`, `mawk`, `sed`, `seq`, `sort` and `wc` from Debian 13 | Work, as they come with Debian |
| The shells `dash` and `bash` 5 from Debian 13 | Work, with pipes, functions, `trap`, background programs and Ctrl+C. A test script gives the same results as on Linux. Only `dash` was also tried by typing commands. |
| `vim.tiny`, `nano`, `less`, `whiptail`, `watch`, `tput`, `stty` from Debian 13 | Work |
| `wget` and `openssl` from Debian 13 | Work, with http and https. They refuse servers with a wrong or old certificate. |
| Programs with windows, such as `xterm` and `dillo` from Debian 13 | Work, see [x11.md](x11.md) |
| `make` and `touch` from Debian 13 | Work: `make` only makes what is older than its sources |
| `top`, `ps`, `free`, `uptime` and `pgrep` from Debian 13 | Work. They show users as numbers. |
| Python 3.13 from Debian 13 | Works: files, threads, `json`, `zlib`, `hashlib`, `asyncio`, sockets and starting programs. It also needs the folder `/usr/lib/python3.13`. |
| `git` 2.47 from Debian 13 | Works: `init`, `add`, `commit`, `log` and `clone` with https |
| `tmux` 3.5 from Debian 13 | Works, also in several windows at once, and goes on when its window closes. It also needs the package `libc-bin`. |
| SQLite 3.46 from Debian 13 | Works, also with a write-ahead log and several programs at once |
| `gcc` 14 from Debian 13 | Works, with `make`. The package `libc6-dev` is needed too. |
| Perl 5.40 from Debian 13 | Works, with its modules for the network |
| C++ with the standard library | Works: text, files, collections and exceptions, also between libraries |
| Lua 5.4.9 | Works, with files and when you type commands. The same test gives the same results as on Linux. |
| Rust, standard library | Works: collections, files, time, input, panics and threads |
| C with `pthread` | Works: locks, conditions, semaphores, signals and ending threads. The same test gives the same results as on Linux. |

Lua is made from the files in its `src` folder with:

```
gcc -O2 -std=gnu99 -static-pie -DLUA_USE_POSIX $(ls l*.c | grep -v luac.c) -o lua -lm
```

Rust was tried with the C library of Android, which needed a small extra piece to
start. The normal way should be this, but it isn't tested yet:

```
rustup target add x86_64-unknown-linux-musl
rustc -O --target x86_64-unknown-linux-musl hello.rs
```

## What works

| | |
|---|---|
| Text | `printf`, `scanf`, colors, reading single keys, and waiting for one |
| Windows | Those of X11, see [x11.md](x11.md) |
| Screen | What the `linux` terminal can do: moving, colors, lines, and a second screen |
| Network | Connections, servers and packets (TCP and UDP, IPv4 and IPv6), and connections inside the computer, with bytes or whole messages (`SOCK_SEQPACKET`), which can also pass on open files |
| Calculating | SSE, and AVX and AVX2 if the processor has them. Not AVX-512. |
| Files | Everything usual, also changing a part, adding to the end, renaming and folders |
| Memory | `malloc`, `mmap`, `mprotect` and `madvise`. Large parts only use memory where the program touches them. Programs that load the same library share it, and after `fork` both have the same memory until one changes it. Also memory or files that several programs share (`mmap`, `shm_open`, `memfd_create`, `shmget`) |
| Libraries | Shared libraries, also when a program loads one later with `dlopen` |
| Threads | Everything that `pthread` and Rust usually need |
| Programs | Starting others (`fork`, `exec`, `wait`), pipes, groups of programs, pausing them, and sessions without a window |
| Terminals | Those that a program makes itself (`openpty`), as `tmux` does |
| Locks | `flock` and `fcntl`, for whole files and parts |
| Signals | Sending them, and functions that are called when one comes, also on a stack of their own |
| Waiting | `poll`, `select`, `epoll`, and timers such as `alarm` |
| Things to wait for | `eventfd`, `timerfd`, `signalfd`, and `inotify` for changes in folders |
| Information | `/proc`, see below |
| Time | The date and time, and waiting |
| Devices | `/dev/null`, `/dev/zero`, `/dev/random`, `/dev/urandom`, `/dev/tty`, `/dev/stdin`, `/dev/stdout`, `/dev/stderr` and `/dev/fd` |

They have the same permissions as you, as all programs do. Ctrl+C, Ctrl+Z, `&` and
windows work as usual. Ctrl+D ends what you type, as on Linux.

## What doesn't work yet

- 3D graphics, and some other things in windows (see [x11.md](x11.md))
- Starting another program in place of this one (`exec`) from a thread that isn't the
  first. From the first one it works.
- Most letters that aren't in Western Europe: they are shown as `?`.

A program that asks for something else gets the answer that Linux gives when it
doesn't know a call. Many programs then do without.

Other differences:

- Names of files are as on a FAT drive in Linux: capital letters don't make another
  name, and some symbols aren't allowed (see
  [files-and-installer.md](files-and-installer.md)).
- `/tmp` is the folder `tmp` in your own folder, so nobody else can read your
  temporary files. They stay after a restart.
- FAT drives don't keep permissions, only a label that says "read-only". So `chmod a-w`
  protects a file from being changed, and `chmod u+w` ends that. Programs of Folf-OS can't remove
  such a file either, but those for Linux can, as they do on Linux. Everything
  else in `chmod` is accepted but changes nothing. Who can use a file depends on its
  folder, see [accounts.md](accounts.md).
- On ext4 and Btrfs drives, links, owners and permissions work as on Linux. An admin is `root` there.
  The whole path of the current folder is checked each time, and not only what comes after it.
- `/proc` only has the files in the list below. Folf-OS doesn't count some things, and they
  are 0 there.
- A program can only start others while more than 8 places are free, and a thread needs a place too (see
  [multitasking.md](multitasking.md)).
- A program can have 128 files open, and the stack is 1 MB.
- A list of `epoll` can be in another one, but not deeper.
- Moving a folder into another one isn't possible, but renaming is. `mv` programs
  copy it instead.
- On FAT, files in `/home` and `/tmp` look as if only their owner can use them, because that is how it
  is here.
- `/` is the top of the drive you are on. `hd1:/notes.txt` also works.
- Files only have the date of their last change, in steps of two seconds.
- The clock of the PC is taken as it is, without a time zone.

## /proc

| | |
|---|---|
| The computer | `cpuinfo`, `loadavg`, `meminfo`, `mounts`, `stat`, `swaps`, `uptime`, `version`, and `hostname`, `osrelease`, `ostype` and `pid_max` in `sys/kernel` |
| Each program, by its number or `self` | `cmdline`, `comm`, `cwd`, `exe`, `fd`, `maps`, `mounts`, `root`, `stat`, `statm` and `status` |

Programs of Folf-OS are there too, without `cwd`, `exe`, `fd` and `root`. Nothing can be changed.

## How it works

Our own programs ask the kernel with `int 0x80`, and Linux programs with the newer
`syscall`. So the kernel always knows which kind is asking. Each kind only gets its
own calls.

`syscall` does almost nothing by itself: it doesn't even switch to the stack of the
kernel. `linux_call_entry` does that, and then everything is as usual.

When a program starts, it finds its arguments, some settings such as `HOME`, and
information about itself on the stack. The C library in the program does the rest.

A program with shared libraries contains the path of its loader, which is a program
too. The kernel puts both in memory and starts the loader. That one finds the
libraries, puts them in memory with `mmap`, and then starts the program. So Folf-OS
knows almost nothing about libraries itself.

Our own programs write new files, which appear when they are complete. Linux
programs can change a file in place, and several can have it open at once.
`shared_files.c` makes sure that they all see the same. The size on the disk is
updated when the last one closes it, or with `fsync`.

| File | Job |
|---|---|
| `X86_64/boot/exceptions.asm` | `linux_call_entry`, where programs enter the kernel |
| `kernel/linux_calls.c` | The list of calls |
| `kernel/program.c` | Puts programs in memory, and the loader |
| `kernel/linux_program.c` | Prepares a program to start |
| `kernel/linux_files.c`, `linux_folders.c` | Files and folders |
| `kernel/linux_locks.c` | Locks on files |
| `kernel/linux_memory.c` | Memory |
| `kernel/shared_memory.c`, `linux_segments.c` | Memory that several programs share |
| `kernel/linux_terminal.c` | The keyboard, and the settings of the terminal |
| `kernel/linux_screen.c` | The screen |
| `kernel/terminals.c`, `linux_terminals.c` | Terminals that programs make, and sessions |
| `kernel/linux_sockets.c` | The network |
| `kernel/linux_wait.c` | Waiting until something can be read |
| `kernel/linux_watch.c` | The same with lists that are kept (`epoll`) |
| `kernel/linux_events.c` | `eventfd`, `timerfd` and `signalfd` |
| `kernel/linux_changes.c` | What happens in folders (`inotify`) |
| `kernel/linux_proc.c`, `linux_proc_text.c` | `/proc`, and what is in its files |
| `kernel/linux_start.c` | `fork`, `exec` and waiting for other programs |
| `kernel/linux_threads.c` | Threads, and waiting until a number in memory changes (`futex`) |
| `kernel/linux_signals.c` | Signals |
| `kernel/linux_info.c` | Time and other information |
| `kernel/streams.c` | Pipes |
| `kernel/shared_files.c` | Files that change in place |
| `X86_64/clock.c`, `kernel/date.c`, `kernel/file_date.c` | The date and time |

`make test` does the same random things with files, pipes and connections on Folf-OS and on the real Linux,
and compares every answer.
