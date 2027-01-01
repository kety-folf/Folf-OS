# The desktop

Type `desktop` to start it, and again to go back to the text screen. Clicking the
X in the corner does the same.

It works like the first versions of Windows did on DOS: Folf-OS starts with the
command line, and the desktop runs on top of it. Everything that works on the
command line also works in its window, including games, without any change.

For now there is one window, which can't be moved yet.

## What it needs

| | |
|---|---|
| Video card | A graphics mode of at least 800 x 600 with 32-bit color. 1024 x 768 is used if there is one. |
| Memory | About 3 MB |
| Mouse | PS/2, or a USB one that the BIOS makes look like that. Without one, the keyboard still works. |

If there is no such graphics mode, `desktop` says so and the text screen stays.

## How it works

- **Graphics mode:** only the BIOS of the video card can switch to it on every PC,
  and that only works in 16-bit mode. So one processor goes back to 16-bit mode
  for a moment.
- **Text:** programs keep printing 80 x 25 characters, but to memory instead of
  the video card. The desktop looks for changes there and draws them.
- **Drawing:** everything is first drawn in a picture in memory. Then the changed
  part is copied to the screen, with the mouse pointer on top.
- **Crashes:** the crash screen is drawn with what is already there, because the
  BIOS may not work any more.

| File | Job |
|---|---|
| `kernel/desktop.c` | The window, and a task that keeps it up to date |
| `kernel/canvas.c` | Draws boxes, letters and the pointer |
| `X86_64/graphics.c` | Finds and starts a graphics mode |
| `X86_64/bios.c`, `bios_call.asm` | Ask the BIOS something |
| `X86_64/mouse.c` | Reads the mouse |
| `X86_64/vga.c`, `print.c` | The text screen, on the video card or in memory |

## Limits

- Programs can't draw windows or use the mouse yet.
- The pointer stands still while Folf-OS is busy with a disk.
- There is no driver for USB mice, so on many newer PCs there is no pointer.
