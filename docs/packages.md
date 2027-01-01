# Packages

Packages are extra programs that Folf-OS can download:

| Command | What it does |
|---|---|
| `pkg list` | Shows all packages, and which are installed or have an update |
| `pkg install snake` | Downloads a program into `/programs` |
| `pkg update` | Updates every installed package |
| `pkg remove snake` | Deletes a program |

Everyone can look at the list. Only admins can change programs. In portable
mode, packages are lost at shutdown like everything else.

## Why it is safe

Whoever makes the packages has a private key, and Folf-OS has the public key
that belongs to it. The package list is signed with the private key, and has the
SHA-256 hash of every program. Folf-OS refuses a list with a wrong signature, a
program with a wrong hash, and a list older than one it has already seen. So it
doesn't matter who runs the server, or who changes something on the way.

This says who made a program, not that the program is good. But programs still
can't do more than the user who runs them (see [accounts.md](accounts.md)).

## Making your own key

Do this once, on your own computer. You need Python.

```
pip install cryptography
python tools/packages.py key
```

- The private key goes to `.folf-os/package-key.pem` in your home folder,
  protected by a password. **Never put it on GitHub or share it.**
- **Make a backup.** Without it, you can't make packages for Folf-OS systems that
  are already installed.
- The public key goes into `src/intf/package_key.h`. That one isn't secret, so
  commit it.

Then build Folf-OS again and install that version. Without a key, `pkg` refuses
to do anything.

## Making the package site

1. Put your programs in the `programs/packages` folder and build Folf-OS (see
   [programs.md](programs.md) for how to write one). They are built, but aren't
   on the Folf-OS disc. Those in `programs` are on the disc, and can be packages
   too.
2. Make a folder for the site, outside this one, with a file `programs.txt`. Each
   line has a name, a version and a description:

   ```
   dice 1.0 Rolls dice
   chess 0.3 Play against the computer
   ```

3. Run `python tools/packages.py build <the folder>`.
4. Put everything in that folder on the web. For GitHub Pages: make a public
   repository called `folf-packages`, push the folder to it, and switch on Pages
   in its settings.

For a new version, change the program and its version in `programs.txt`, then do
steps 3 and 4 again. Keep `packages.txt` in the folder: the number in it has to go
up each time, or Folf-OS thinks the list is old.

Folf-OS looks at the address in `src/intf/package_key.h`. To try another one, an
admin can write it in a file: `write /pkgsite.txt http://192.168.1.5:8000/`. The
packages there still need the right signature.

## How it works

| File | Job |
|---|---|
| `tools/packages.py` | Makes the key and the site |
| `kernel/package_command.c` | The `pkg` command |
| `kernel/package_site.c` | Downloads from the site, and checks the hash |
| `kernel/package_list.c` | Reads the list |
| `kernel/signed_text.c` | Checks that a text file is signed |
| `kernel/signature.c` | Checks Ed25519 signatures |
| `kernel/sha512.c` | A hash that signatures need |
| `kernel/number25519.c` | Calculating with very big numbers |

The highest list number that was seen is in `/boot/packages.a` and
`/boot/packages.b`.

## Limits

- A package is one program of up to 16 MB, and there can be 100 packages.
- Folf-OS itself is updated in another way (see [updates.md](updates.md)).
- If the power fails at the wrong moment during an update, that program can be
  missing. Install it again.
- If your private key is stolen, the only solution is a new key in a new version
  of Folf-OS.
