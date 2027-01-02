# The text editor

A part of Folf-OS 2.8 and newer, in the menu of the [desktop](desktop.md). You can also double-click
a text in [Files](files.md) or on the background, drop it on the editor's window, or type
`edit notes.txt`. If that file doesn't exist yet, saving makes it.

| To do this | Key |
|---|---|
| Save | Ctrl+S |
| Open, or start a new text | Ctrl+O, Ctrl+N |
| Undo and redo | Ctrl+Z, Ctrl+Y |
| Cut, copy and paste | Ctrl+X, Ctrl+C, Ctrl+V |
| Mark everything | Ctrl+A |
| Mark a part | Shift and arrow keys, or drag with the mouse. A double-click marks a word. |
| Find, and find the next one | Ctrl+F, Ctrl+G |
| Go to the next or last word | Ctrl and arrow keys |
| Go to the start or end | Ctrl+Home, Ctrl+End |

A `*` after the name means that something isn't saved. Closing the window, signing out and shutting
down ask about it first.

Saving writes a new file, which takes the place of the old one when it is complete. If the drive is
full, the old one is still there.

## How it works

| File | Job |
|---|---|
| `programs/built_in/edit.c` | The window, keys and the mouse |
| `programs/built_in/edit/buffer.c` | The text, and what can be undone |
| `programs/lib/clipboard.h` | Copy and paste, also for other programs |

`tests/edit_test.c` uses the window, and compares undo with a simpler way.

## Limits

- Texts up to 16 MB, and up to 4 MB to copy at once.
- Long lines aren't broken. The window moves sideways instead.
- Letters outside ASCII show as `?`, like everywhere in Folf-OS, but they stay in the file. They
  can't be typed.
- The last 4000 changes can be undone, or less if they are big.
- It doesn't notice when another program changes the file.
- It only works on the desktop.
