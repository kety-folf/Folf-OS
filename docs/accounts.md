# Accounts and permissions

Installing Folf-OS asks you to make the first account, which is an admin. After
that, Folf-OS asks for a name and password when it starts. Portable mode has no
accounts, and everything is allowed.

| Command | What it does |
|---|---|
| `whoami` | Show who is logged in |
| `logout` | Let someone else log in. On the desktop: **Sign out** |
| `passwd` | Change your password. Admins can also change someone else's: `passwd bob` |
| `users` | List the accounts |
| `adduser bob` | Make an account (admin only) |
| `deluser bob` | Delete an account, but keep its files (admin only) |

## Who can use what

These rules are for the disk Folf-OS is installed on. Programs have the
permissions of the person who runs them.

| Place | Normal user | Admin |
|---|---|---|
| `/home/<your name>` | Everything | Everything |
| Other folders in `/home` | Nothing | Everything |
| `/boot` | Nothing | Everything, except the accounts file |
| Anywhere else, like `/programs` | Read and run | Everything |
| Other drives, and `ram:` | Everything | Everything |

FAT has no place to store who owns a file, so permissions depend on the folder.

## What this doesn't protect against

- **Another way of starting the computer.** The disk isn't encrypted. Anyone who
  can start the computer from the boot disc or another system can read it all.
- **Shared places.** Files on `ram:` and other drives can be read by everyone,
  and stay there after you log out.

## If you can't log in

Another admin can use `passwd` to give you a new password. If there is no other
admin, or Folf-OS says the accounts are damaged, start from the boot disc, choose
portable, copy your files to another drive, and install again.

## How it works

| File | Job |
|---|---|
| `kernel/accounts.c` | Keeps the list of accounts |
| `kernel/sha256.c` | Hashes passwords (PBKDF2, 600,000 rounds) |
| `kernel/permissions.c` | Decides who can use what |
| `kernel/login.c` | The login screen and commands |

- Passwords are never stored, only their hashes. The list is saved in a new file
  before the old one is deleted, so losing power can't lose it.
- **Code that uses a file for someone must call `permissions_check` first.** The
  file system itself doesn't check.
- Each installed disk has a random ID in `/boot/disk.id`, which GRUB gives to the
  kernel. Without it, someone could put their own Folf-OS files on another disk
  and trick the kernel into using the accounts there.
