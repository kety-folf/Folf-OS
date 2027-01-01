# Programs

Type a program's name to run it, with anything it needs after it:

```
hello Folf
count notes.txt
```

Folf-OS looks in the current folder, then in `/programs` on the same drive. A
path such as `hd0:/games/snake` works too. Ctrl+C stops a program, and `&` after
it runs it in the background.

## Writing one

Put a `.c` file in the `programs` folder and build Folf-OS. That's all:
`programs/snake.c` becomes the program `snake`. To offer it as a download instead,
see [packages.md](packages.md).

```c
#include "folf.h"

int main(int argc, char** argv) {
    print("Hello!\n");
    return 0; // anything else means there was a problem
}
```

[folf.h](../programs/lib/folf.h) lists everything a program can use: the screen,
the keyboard, files, time and memory. The usual C library (`stdio.h` and so on)
isn't available. For games there is also
[game.h](../programs/lib/game.h), see [games.md](games.md).

| Example | Shows |
|---|---|
| `hello` | Arguments and colors |
| `guess` | Reading from the keyboard |
| `count` | Reading and writing files |
| `timer` | Waiting, best in the background: `timer 60 &` |
| `primes` | A lot of work, to try running something else meanwhile |
| `naughty` | What happens when a program breaks the rules |

## How it works

Programs run in the CPU's user mode, where they can only use their own memory.
For anything else they ask the kernel, with `int 0x80`. The kernel checks every
address it is given. A program that breaks a rule is stopped, its memory is
freed, and files it hadn't finished writing are thrown away.

| File | Job |
|---|---|
| `kernel/program.c` | Finds, loads and runs programs |
| `kernel/elf.c` | Checks and reads program files |
| `kernel/system_calls.c` | Does what programs ask for |
| `kernel/open_files.c` | Files that a program has open |
| `X86_64/user_memory.c` | A program's memory |
| `X86_64/enter_user.asm` | Switches to user mode and back |

To add a system call, add it to `system_calls.c`, `folf.h` and `folf.c`. Don't
change the numbers of existing ones, or older programs will stop working.

## Limits

- Up to 15 programs run at a time (see [multitasking.md](multitasking.md)).
- A program can have 8 files open, and can't list or make folders.
- A program file can be up to 16 MB, and its stack is 256 KB.
- Linux and Windows programs don't work.
