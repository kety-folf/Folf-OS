# Running several programs

| Type | What it does |
|---|---|
| `primes 5000000 &` | Start a program in the background |
| Ctrl+Z | Pause the current program |
| `fg` | Go on with it. `fg 2` does that with program 2. |
| `bg` | The same, but in the background |
| Ctrl+C | Stop the current program |
| `tasks` | List running programs, and which processor each one is on |
| `stop 2` | Stop program 2 |
| `ls \| sort` | Give what one program prints to the next one |
| `ls > list.txt` | Put it in a file instead of on the screen |
| `ls >> list.txt` | Add it to the end of a file |
| `count < notes.txt` | Let a program read a file instead of the keyboard |
| `time primes 100000` | Show how long a program takes |

Up to 95 programs can run at once, but each window of the
[desktop](desktop.md) counts as one, and so does every extra thread of a program. The last 8 places are only for what you start
yourself, so a program that keeps starting others can't lock you out. `tasks` shows those of all windows.

Closing a window stops its programs. Those that made a session of their own, such as `tmux`, go
on until you log out.

Only the one in the foreground gets what you type; others wait if they need the
keyboard. Ctrl+C, Ctrl+Z, `fg` and `stop` work on everything that was started
together: all programs of a line with `|`, and what those started. Logging out stops all of them, so that they don't keep running with your
permissions. For programs that should always run, see [services.md](services.md).

## Programs that work together

Built-in commands such as `ls` and `help` can only be the first in a line with `|`.
After that come programs, at most 8 in total. These are made for it:

| Program | What it does |
|---|---|
| `sort` | Put lines in order |
| `find <text>` | Show only the lines with a text. Capital letters don't matter. |
| `count` | Count lines, words and letters |

Between two programs is a pipe: a piece of memory of 64 KB. When it is full, the
first one waits until the second one has read something. When nobody reads any more,
the first one is stopped. Error messages of the command line always go to the screen.

Put quotes around a name or text that contains `|`, `<`, `>`, `&` or a space.

A text file that starts with `#!` and a program, such as `#!/bin/sh`, can be started
like a program. That one then reads it. `/bin` means `/usr/bin`, where programs for Linux are.
Folf-OS has no such program itself, but the ones from Linux work, see
[linux.md](linux.md).

## How it works

Every program is a task, with its own memory, registers, stack in the kernel,
open files, current folder and text color. Task 0 is the kernel's own, and runs
the shell. On the desktop, each window has another task with a shell. When more tasks want to run than there are processors, they take turns
of 10 ms.

**Only programs are interrupted, never the kernel.** Kernel code can change files
or lists without locks, but it must follow two rules:

- In a loop that waits for something, call `timer_rest()`. Otherwise everything
  else stops.
- `timer_rest()` and `tasks_yield()` let other tasks run, so don't call them
  halfway through changing something.

| File | Job |
|---|---|
| `kernel/tasks.c` | Chooses which task runs, and switches |
| `X86_64/task_switch.asm` | Swaps the registers and stack |
| `X86_64/floats.c` | The registers for SSE and AVX |
| `kernel/program.c` | Starts and ends programs |
| `kernel/command_line.c` | Splits what you type at `\|`, `<`, `>` and `&` |
| `kernel/streams.c` | Pipes, and files that programs print to |
| `kernel/program_call.c` | What programs can ask about other programs |
| `kernel/input.c` | Keeps your half-typed command below what programs print |

## Threads

A program with threads does several things at once in the same memory. Linux programs
can have them, see [linux.md](linux.md). Our own programs have no call for it yet.

Each thread is a task, so threads take turns like programs do, and can run on several
processors. The first one stands for the whole program: it has the open files, the
folder and the number that `tasks` shows, and stays until all others have ended.

When one thread gives memory back, another processor may still remember where it was.
So `processors_forget_pages()` interrupts those that run the same program, and waits
until they have forgotten it. Only then somebody else gets the memory.

## Several processors

Folf-OS uses up to 16 processors. A core that can run two threads counts as two,
so an 8-core CPU with 16 threads is used completely. With one, everything still
works.

- **Programs really run at the same time**, one on each processor.
- **The kernel runs on one processor at a time.** A program that makes a system
  call takes the kernel lock first, and waits if another one has it. That is why
  the rules above are still enough.
- With more than one processor, the I/O APIC delivers the keyboard's and clock's
  interrupts, instead of the old PIC. Without an I/O APIC, only one is used.
- The keyboard and the clock always use the first processor, and their interrupts
  don't take the lock. What they share with the rest must be safe to change at
  any moment.

At startup, `acpi.c` asks the BIOS's tables which processors there are, and
`processors.c` wakes them one by one. Each gets its own stack, timer and page
table.

| File | Job |
|---|---|
| `X86_64/acpi.c` | Finds the processors |
| `X86_64/start_processor.asm` | The first code a new processor runs |
| `X86_64/processors.c` | Starts them, and has the kernel lock |

Four copies of `primes 2000000` at once, in VMware:

| Processors | Time |
|---|---|
| 1 | 5.0 s |
| 2 | 2.9 s |
| 4 | 1.8 s |

## Limits

- A program without threads uses one processor at a time, so it doesn't get faster.
- Programs that mostly use files or the screen gain little, because they wait for
  the kernel lock.
- Built-in commands, such as `cp` and `ping`, can't run in the background.
