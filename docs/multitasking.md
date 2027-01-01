# Running several programs

| Type | What it does |
|---|---|
| `primes 5000000 &` | Start a program in the background |
| Ctrl+Z | Move the current program to the background |
| Ctrl+C | Stop the current program |
| `tasks` | List running programs, and which processor each one is on |
| `fg 2` | Bring program 2 back to the foreground |
| `stop 2` | Stop program 2 |

Up to 23 programs can run at once, but each window of the
[desktop](desktop.md) counts as one. `tasks` only shows those of its own window.

Only the one in the foreground gets what you type; others wait if they need the
keyboard. Logging out stops all of them, so that they don't keep running with your
permissions.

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
| `kernel/program.c` | Starts and ends programs |
| `kernel/input.c` | Keeps your half-typed command below what programs print |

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

- One program uses one processor at a time, so a single program doesn't get
  faster.
- Programs that mostly use files or the screen gain little, because they wait for
  the kernel lock.
- Programs can't start other programs or talk to each other.
- Built-in commands, such as `cp` and `ping`, can't run in the background. While
  `cp` copies a big file, programs wait.
