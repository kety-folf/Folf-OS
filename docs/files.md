# Files

The file explorer is a part of Folf-OS, in the menu of the [desktop](desktop.md). You can
also type `files`, or `files hd1:/photos` to start in another folder. It doesn't work on
the text screen.

On the left are your home folder, [the desktop](#on-the-desktop) and all drives. A small
window has no room for that. There, go up until you see all drives. [Flash drives](usb.md) show up
when you plug them in.

## Using it

| To do this | With the mouse | With the keyboard |
|---|---|---|
| Mark something | Click it | Arrow keys, or its first letter |
| Mark more | Ctrl or Shift, and click | Shift and arrow keys, or Ctrl+A for all |
| Open it | Double-click | Enter |
| Go to the folder above | **Up** | Backspace |
| Go to where you were | **Back** | |
| Go to any folder | Click the white line with the path | Ctrl+L |
| Move to another folder, or copy to another drive | Drag it there | |
| Copy, cut and paste | **Copy**, **Cut** and **Paste** | Ctrl+C, Ctrl+X and Ctrl+V |
| Rename | **Rename** | Ctrl+R |
| Delete | **Delete** | Del |
| New folder | **New folder** | Ctrl+N |
| [Properties](#properties) | In the menu of the right button | Ctrl+P |
| Icons, or a list with sizes and dates | **List** and **Icons** | Tab |
| Sort the list | Click **Name**, **Size** or **Changed** | |

The right button of the mouse opens a menu with the same things.

What opens depends on what is in the file, and not on its name:

| File | |
|---|---|
| Program, also for Linux, or a script | Starts in a new window |
| Picture | Opens in [Pictures](settings.md#pictures) |
| Sound (WAV) | Is [played](sound.md) |
| Text | Opens in the [text editor](editor.md) |

## Dragging

Drop things on a folder, on a place at the left, in another Files window or on the background of the
desktop. On the same drive they move, and to another drive they are copied. Hold Ctrl to copy or
Shift to move. Icons on the background can be dragged into a Files window too.

Copy and paste also work between windows. What other programs change in the folder shows up after
about a second.

## Properties

This shows where something is, its size and when it was changed. The rest depends on what
it is:

| | Also shows |
|---|---|
| Picture | Width, height and colors |
| Program | If it is for Folf-OS or Linux, and how much memory it needs to start |
| Script | The program that runs it |
| Text | How many lines and words, up to 16 MB |
| WAV sound | Its quality |
| Folder, or several things | How many files and folders are in it, and their size together |
| Drive | The device, and how much is free |
| Anything on ext4 or Btrfs | Its owner, who can use it, and where it leads to if it is a [link](other-drives.md#links) |

If nothing is marked, it is about the folder that is open. It looks into the file, so a wrong
name doesn't matter. It also knows ZIP, gzip, PDF, MP3 and a few more, but only their name.

## On the desktop

Everything in the folder `Desktop` in your home folder is also on the background of the
desktop, such as `hd0:/home/kety/Desktop`. Folf-OS makes that folder. To put something
there, drag it to the background, click it with the right button and choose **Copy to desktop**, or copy it to the
folder in any other way. The desktop shows changes after about a second.

| To do this | With the mouse |
|---|---|
| Open something, or start a program | Double-click it |
| Move it to a folder | Drag it into a Files window |
| Show the folder in Files, to rename or delete things | The right button |

Programs start like this too, also those for Linux, and scripts that begin with `#!`. They
can't get any arguments that way. If one only prints something, its window stays open.

## Rules that protect files

- Nothing is ever replaced. If a name is already used, the copy becomes `cat (2).png`.
- A file or folder that moves to another place is only deleted once all of it is copied.
- Holding Esc stops copying. Half a file never stays, but what was copied before it does.
- Deleting asks first. There is no way to get something back.
- You can do the same as on the command line, and no more: see [accounts.md](accounts.md).

## How it works

It is a normal program that draws its whole window. Every change goes through the kernel,
which checks what this person may do.

| File | Job |
|---|---|
| `programs/built_in/files.c` | The window, keys and clicks |
| `programs/built_in/files/things.c` | What is in the folder, and its order |
| `programs/built_in/files/work.c` | Copies, moves and deletes whole folders |
| `programs/built_in/files/dialog.c` | Details, the menu and progress |
| `programs/lib/dialog.c` | Questions |
| `programs/built_in/files/inspect.c` | Finds out what is in a file, for Properties |
| `programs/lib/files.h`, `paint.h`, `dialog.h` | What other programs can use too |
| `kernel/folder_call.c` | Does what it asks for |
| `kernel/clipboard.c` | Remembers what was copied, or what the mouse holds |
| `kernel/desktop_icons.c` | The files on the desktop |
| `kernel/file_icons.c` | The icons for both |

## Limits

- The icons on the desktop are always sorted by name, and there are at most 96. They need
  a mouse: with the keyboard, use the folder in Files.
- It shows up to 4000 things in a folder. Copying and deleting a folder takes all of them.
- A folder that moves to another folder is copied, also on the same drive, so that takes
  longer than with a file.
