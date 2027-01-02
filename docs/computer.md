# PC info and the task manager

Both are parts of Folf-OS, in the menu of the [desktop](desktop.md).

## PC info

Shows the processor, memory, screen, disks, network card and version of Folf-OS. Type
`pcinfo` to open it. On the text screen that prints the same.

| Line | Meaning |
|---|---|
| Kernel | How much memory the kernel takes |
| Threads | How many programs can run at the same time. Folf-OS uses up to 16. |
| Speed | Measured, and not what the processor can reach for a short time |
| Memory | What Folf-OS can use. The computer keeps a part for itself. |
| Address | On the network. "None" until something uses the network. |

## Task manager

Press Ctrl+Shift+Esc, or type `taskmanager`. It measures once a second.

| To do this | With the mouse | With the keyboard |
|---|---|---|
| Choose a program | Click it | Arrow keys |
| End it | **End program** | Del |
| Sort | Click the name of a column | Tab |
| See the [services](services.md) | The tab **Services** | Left and right arrow |
| Close | The X | Esc |

- **Processor** is the part of the whole computer. With four threads, a program that is
  always busy with one of them shows 25%.
- **Folf-OS** is the kernel, the desktop and the command lines. Its memory includes what it
  remembers of files, to read them faster. It can't be ended.
- A program for Linux can ignore that it should end. Then the button becomes **Force it to
  end**, which always works. What a program didn't save is lost.

On the text screen, use `tasks` and `stop` (see [multitasking.md](multitasking.md)).

## How it works

Each time a processor switches to another program, the kernel adds up how long the last one
ran, with a fast clock in the processor. The memory of a program is counted when something
asks for it.

| File | Job |
|---|---|
| `programs/built_in/pcinfo.c` | PC info |
| `programs/built_in/taskmanager.c` | The task manager |
| `programs/built_in/taskmanager/services_tab.c` | Its list of services |
| `programs/lib/computer.h` | What other programs can use too |
| `kernel/computer_call.c` | Collects everything |
| `kernel/tasks.c` | Measures how long programs run |
| `x86_64/cpu_info.c` | Asks the processor for its name |

## Limits

- It doesn't show temperatures, fans, the graphics card, or who made the computer.
- Every program can see and end the other programs of the same person, as with `stop`.
