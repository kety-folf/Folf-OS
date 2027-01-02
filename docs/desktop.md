# The desktop

It opens by itself after you log in on the [login screen](accounts.md#the-login-screen).
In portable mode there is none: to stay on the text screen, press any key while it says
so. Type `desktop` to open it later.

It works like the first versions of Windows did on DOS: Folf-OS starts with the
command line, and the desktop runs on top of it. Every window has its own command
line, so everything that works there also works in a window, including games,
without any change.

## Using it

| To do this | With the mouse | With the keyboard |
|---|---|---|
| Open the menu | **Menu** in the corner | Ctrl+Esc, or the Windows key |
| Open the [task manager](computer.md#task-manager) | In the menu | Ctrl+Shift+Esc |
| Choose in the menu | Click | Arrow keys and Enter, or Esc to close it |
| Go to another window | Click it, or its button on the bar | Alt+Tab or Ctrl+Tab |
| Move a window | Drag its title | |
| Resize a window | Drag an edge or corner | |
| Maximize it, and back | The box next to the X, or double-click the title | Alt+F10 |
| Full screen, and back | **Full screen** in the menu | Alt+Enter |
| Minimize a window | **_**, or its button on the bar | Alt+F9 |
| Close a window | **X** | Alt+F4, or type `exit` |
| Scroll | The wheel | Page Up and Page Down |
| Copy text from a command line | Drag over it | |
| Paste it there | The right button | |
| Open a file on the background | Double-click it, see [files.md](files.md#on-the-desktop) | |

A bigger window shows more lines and longer ones. The smallest is 40 x 12
characters, and the biggest is the screen, up to 240 x 80 characters. Programs
made for Folf-OS use at most 160 x 64 of them. Games always
have 80 x 25, so they get bigger characters instead, and the window can't be
smaller than that.

What you copy works in every window: from a command line into the [text editor](editor.md), or files
from one [Files](files.md) window to another. It is forgotten when you sign out. Pasting several lines
into a command line also runs them, so look at them first.

The date and time are in the bottom right corner. They come from the clock in the PC, so
set that one to your time zone. The version of Folf-OS is at the top of the background.

There can be 8 windows. Closing one also stops the programs in it, and those in
its background. Only one window can use the network at a time.

The menu has a command line, [Files](files.md), the [text editor](editor.md), [Pictures and Settings](settings.md),
[PC info and the task manager](computer.md), [Disks](disks.md), every program in
`/programs`, and:

| | |
|---|---|
| Exit to the text screen | Close the desktop, but stay logged in |
| Sign out | Stop everything and let someone else log in. Also: `logout` |
| Restart | Stop everything and restart. Also: `reboot` |
| Shut down | Stop everything and switch the computer off. Also: `shutdown` |

These close all windows, so you have to choose them twice if there are any. If a
text isn't saved, its window asks about that first.

## What it needs

| | |
|---|---|
| Video card | A graphics mode of at least 800 x 600 with 32-bit color. 1024 x 768 is used if there is one, until you [choose another](settings.md#the-size-of-the-screen). |
| Memory | About 3 MB at 1024 x 768 and 8 MB at 1920 x 1080, and as much again for a picture as the background |
| Mouse | PS/2 or [USB](usb.md). Without one, use the keyboard. |

If there is no such graphics mode, it says so and the text screen stays.

## How it works

- **Graphics mode:** only the BIOS of the video card can switch to it on every PC,
  and that only works in 16-bit mode. So one processor goes back to 16-bit mode
  for a moment. With [UEFI](uefi.md) there is no such BIOS: the loader switches to it
  before Folf-OS starts, and it stays.
- **Consoles:** a console is a screen of characters, the keys that were typed for it,
  and what a game shows. Each window has one, and so does the text screen. A task
  prints to its console and never knows if that is a window. The desktop looks for
  changes there and draws them.
- **Resizing:** the console gets another number of rows and columns. If the cursor
  doesn't fit any more, rows at the top are lost. Long lines are cut off, but come
  back in a wider window. Only the command you are typing is broken into lines
  again.
- **Windows:** each one is a task that runs a command line on its console. The
  desktop itself runs in the task of the first command line, which waits for it.
- **Drawing:** everything is first drawn in a picture in memory, and only the parts
  that changed. Then those are copied to the screen, with the mouse pointer on top.
- **Closing:** nothing is stopped by force. The command line of the window sees
  that it has to end, stops its programs, and then the window is cleaned up.
- **Switching off:** tables from the BIOS (ACPI) say which value to write where. If
  that doesn't work, it says that it is safe to switch off the computer.
- **Crashes:** the crash screen is drawn with what is already there, because the
  BIOS may not work any more.

| File | Job |
|---|---|
| `kernel/desktop.c` | Windows, the bar and the menu |
| `kernel/clipboard.c` | What was copied |
| `kernel/gui.c` | What it shares with the login screen: the graphics mode, the mouse and boxes |
| `kernel/console.c` | The text, keys and game of each window |
| `kernel/canvas.c` | Draws boxes, letters, pictures and the pointer |
| `kernel/background.c` | What is behind the windows |
| `kernel/desktop_icons.c` | The files on the background |
| `X86_64/graphics.c` | Finds and starts a graphics mode |
| `kernel/screen_size.c`, `screen_size_file.c` | The size that someone chose |
| `X86_64/bios.c`, `bios_call.asm` | Ask the BIOS something |
| `X86_64/mouse.c` | Reads the mouse |
| `X86_64/acpi.c`, `power.c` | Switch the computer off |

## Limits

- Programs can show text, one picture and a game made of characters in their window,
  see clicks, the wheel, and where the mouse goes while its button is down, and open a window with
  another program. They can't see the mouse move otherwise.
- Programs that don't know the wheel get three arrow keys for each step, if they use the whole window.
  The command line doesn't scroll back. `less` only knows the wheel after another key, such as an arrow.
- From a command line, only what is in the window can be copied. Letters outside ASCII become `?`.
- The pointer stands still while Folf-OS is busy with a disk.
- Mice with USB need a PC from about 2012 or newer (see [usb.md](usb.md)).
