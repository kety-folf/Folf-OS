# Services

A service is a program without a window that always runs: it starts with the computer, before
anyone logs in, and goes on until the computer is switched off. This needs an installed Folf-OS.

```
service add web /programs/web 80
service start web
```

| Type | What it does |
|---|---|
| `service` | List them |
| `service start web` | Start it. `stop` and `restart` work too. |
| `service on web` | Start it with the computer. `off` ends that. |
| `service log web` | Show the end of what it printed |
| `service add web <program>` | Make a new one |
| `service remove web` | Remove it, and its log |

The tab **Services** of the [task manager](computer.md#task-manager) does the same. Everyone can see the list, but only admins
can change something.

## The file of a service

Each one has a text file in `/boot/services`, here `web.txt`:

```
# the web server
run /programs/web 80
after network files
user web
folder /home/web
restart yes
start boot
```

| Word | Meaning | Without it |
|---|---|---|
| `run` | The program and its arguments. Put quotes around a name with spaces. | It is needed |
| `after` | What has to run before: other services, or `network` | Starts at once |
| `user` | Whose files it can use | Nobody's |
| `folder` | Where it starts | The folder of its user, or `/` |
| `restart` | `yes` or `no`: start it again when it ends | `no`, but `service add` writes `yes` |
| `start` | `boot` or `hand` | `boot` |

A change counts from the next start.

A service that ends within 10 seconds, 5 times in a row, isn't started again. `service` then says
why, and the log says more. `after` only waits until the other one runs, not until it is ready to
answer.

## What a service can do

It never has the rights of an admin, also if its user is one. It can read what
[everyone](accounts.md) can, and use the files of its user. It can't use the screen, the
keyboard or the clipboard, or see other programs' open files. There can be 16 services, with up to 32 programs and
threads each.

What it prints goes to `/boot/services/web.log`, with the time. From 256 KB on, that file becomes
`web.old` and a new one starts.

## Stopping

Stopping a service first asks all of its programs to end, and stops them after 5 seconds. When
the computer is switched off, those that started last end first.

Linux programs get `SIGTERM`. Our own ones can ask with [services.h](../programs/lib/services.h),
from Folf-OS 3.0 on:

```c
#include "services.h"

int main() {
    while (!stop_is_wanted()) {
        print("Still here\n");
        sleep_ms(60000); // ends early when it should stop
    }
    print("Saving...\n");
    return 0;
}
```

A program that never calls it is stopped at once.

## How it works

One task of the kernel, `kernel/services.c`, looks after all of them 20 times a second. It starts
them, reads what they print, and cleans up after them. The command and the task manager only tell it what to do.

Every task of a service points to an `Identity` (see `permissions.h`) instead of belonging to the
person who is logged in. The functions in `permissions.c` always look at that first.

| File | Job |
|---|---|
| `kernel/services.c` | Starts, watches and stops them |
| `kernel/service_file.c` | Reads the text files |
| `kernel/service_command.c` | The `service` command, and the calls for the task manager |
| `programs/built_in/taskmanager/services_tab.c` | The tab |
| `programs/lib/services.c` | For programs |

It doesn't read the `.service` files of systemd, and programs for Linux can't talk to it as they do
with systemd.
