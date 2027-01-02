# Fluffchat

Chat with everyone on a [Fluffchat server](https://github.com/kety-folf/fluffchat-server), also with
those who use the [Python version](https://github.com/kety-folf/fluffchat-client) with a window. It is
a [package](packages.md). `chat` is another program: it connects two computers without a server.

Type `pkg install fluff` once, and then `fluff`. It asks for the server, your name and the key of that server. It remembers them
in `fluffchat.txt` in your folder, with a key for each server. `fluff 192.168.1.2 kety` goes to that
server instead, with the key you used there before. **Change** goes to another server or changes the key.

Enter sends a message. Page Up, Page Down, the arrow keys and the wheel show older ones, and Ctrl+V
pastes.

## Keys

Everyone on a server needs the same key, or they can't read each other's messages. Whoever runs the
server chooses one and tells it to the others, but not in the chat itself. It has 4 to 56 letters.

The server doesn't know the key. It only passes messages on, so there is nothing to change there. In the
Python version, change `thisIsATest` in `fluffchat-client.py`.

- **With the usual key, messages aren't private.** It is in the public source code of every version.
- With a long key that is hard to guess, others can't simply read them. But this is an old and simple way
  to encrypt: it shows when messages start the same, and it can't prove who wrote one. Don't use it for
  anything important.
- The key is in `fluffchat.txt` as normal text.

## How it works

| File | Job |
|---|---|
| `programs/packages/fluff.c` | The window, keys and connection |
| `programs/packages/fluff/message.c` | Makes and reads messages, in the form of the Python version |
| `programs/packages/fluff/blowfish.c` | The Blowfish cipher |
| `programs/lib/date.h` | The date and time, also for other programs (system call 71) |

`tests/fluffchat_message_test.c` compares messages with some from the Python version, and
`tests/fluffchat_test.c` uses the window.

## Limits

- It needs the desktop of Folf-OS 2.8 or newer. Up to 3.6, messages go without the date.
- Letters outside ASCII show as `?`, and can't be typed.
- It remembers 300 lines, until it is closed.
- It can't read the console version of the Python client, which doesn't encrypt.
- The server always uses port 5002.
