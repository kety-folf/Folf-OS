# Programs

Type a program's name to run it, with anything it needs after it:

```
hello Folf
count notes.txt
```

Folf-OS looks in the current folder, then in `/programs` and `/usr/bin` on the same
drive. Programs for Linux are in `/usr/bin`, see [linux-packages.md](linux-packages.md). A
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

Programs that use their whole window, or get something from the web, also need
[app.h](../programs/lib/app.h). The [browser](browser.md) shows how. A bigger
program can have more files, in a folder with its name next to it.

For buttons, clicks and pictures there is [window.h](../programs/lib/window.h), and
[picture.h](../programs/lib/picture.h) reads picture files. These only work on the
desktop of Folf-OS 1.2 or newer. [Settings](settings.md) shows how. The size of the
whole screen is in [screen.h](../programs/lib/screen.h), for Folf-OS 1.7 or newer.
The accounts are in [accounts.h](../programs/lib/accounts.h), for Folf-OS 1.8 or newer.

To work with files and folders there is [files.h](../programs/lib/files.h): dates, names,
new folders, drives, more kinds of clicks and keys, and opening other windows.
[paint.h](../programs/lib/paint.h) draws a whole window in the style of the desktop. Both
are for Folf-OS 2.0 or newer, and the [file explorer](files.md) shows how. So is
[computer.h](../programs/lib/computer.h), about the computer and what runs on it.
[words.h](../programs/lib/words.h) writes sizes and times for people.

For Folf-OS 3.0 or newer, [services.h](../programs/lib/services.h) is for programs that always run, see
[services.md](services.md).

For Folf-OS 2.7 or newer, [disks.h](../programs/lib/disks.h) changes partitions and formats them
(see [disks.md](disks.md)). [dialog.h](../programs/lib/dialog.h) asks questions in a window of paint.h.
For Folf-OS 2.8 or newer, [clipboard.h](../programs/lib/clipboard.h) has copy and paste, dragged files,
the wheel of the mouse, and a question before the window closes. The [text editor](editor.md) shows how.
`file_size` in files.h also works for files over 4 GB, which folders can't show.

Links, owners and permissions are in [links.h](../programs/lib/links.h), from Folf-OS 3.3 on. They
only work on ext4 and Btrfs drives. In a folder, a link is shown as a file.

[sound.h](../programs/lib/sound.h) plays sound, for Folf-OS 4.0 or newer. See [sound.md](sound.md).

A program can open windows of its own and draw every pixel with
[pixels.h](../programs/lib/pixels.h), for Folf-OS 3.5 or newer. It hears where the mouse is and when keys
go down and up. Folf-OS draws the frame, and its buttons work by themselves: a program only hears
that someone wants to close the window.

```c
#include "connect.h"
#include "pixels.h"

static uint32_t colors[100 * 300];

int main() {
    struct PixelWindow window = { .x = PIXELS_ANYWHERE, .width = 300, .height = 100, .title = "Blue" };
    struct PixelPart all = { 0, 0, 300, 100, 300, colors };
    struct PixelEvent event = { 0 };
    int mine = MY_WINDOWS;

    for (int i = 0; i < 300 * 100; i++) {
        colors[i] = 0x2040C0;
    }
    int number = pixels_open(&window);
    if (number < 0) {
        print("This needs the desktop.\n");
        return 1;
    }
    pixels_show(number, &all);
    while (event.kind != PIXELS_ASK_CLOSE) {
        wait_for_any(&mine, 1, 10000);
        pixels_next_event(&event);
    }
    return 0;
}
```

To start other programs, or to read what `|` and `<` give, there is
[start.h](../programs/lib/start.h), for Folf-OS 1.4 or newer. What you `print` goes to
the right place by itself.

```c
#include "start.h"

int main() {
    char* words[] = { "primes", "1000" };
    int number = program_start(words, 2); // it runs at the same time

    if (number < 0) {
        print_problem("primes", number);
        return 1;
    }
    return program_wait(number);
}
```

To talk to other computers or other programs, there is
[connect.h](../programs/lib/connect.h), for Folf-OS 1.5 or newer. See
[networking.md](networking.md).

Programs made for Linux can also work, see [linux.md](linux.md).

Any program can read from the web without asking. So a bad program could also send
away what it can read. Only run programs that you trust.

| Example | Shows |
|---|---|
| `hello` | Arguments and colors |
| `guess` | Reading from the keyboard |
| `count` | Reading and writing files, or what `\|` gives |
| `sort`, `find` | Reading what another program prints |
| `time` | Starting another program |
| `chat` | Connections between two programs or computers |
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
| `kernel/program_call.c` | Input, output and starting other programs |
| `kernel/open_files.c` | Files and pipes that a program has open |
| `kernel/pixel_windows.c` | Windows that a program draws itself |
| `kernel/app_screen.c` | Whole windows of text, and all keys |
| `kernel/web_call.c` | Gets something from the web for a program |
| `X86_64/user_memory.c` | A program's memory |
| `X86_64/enter_user.asm` | Switches to user mode and back |

To add a system call, add it to `system_calls.c`, and to `folf.h` and
`folf.c` (or `game` or `app`). Don't
change the numbers of existing ones, or older programs will stop working.

## Limits

- Up to 95 programs run at a time (see [multitasking.md](multitasking.md)).
- A program can have 8 files and ends of pipes open.
- A program file can be up to 16 MB, and its stack is 256 KB.
- `read_line` shows what it reads, also when that comes from a file or program. Use
  `read_input` there.
- Windows programs don't work.
