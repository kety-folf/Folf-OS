# Accounts and permissions

Installing Folf-OS asks you to make the first account, which is an admin. After
that, Folf-OS shows the login screen when it starts. Portable mode has no
accounts, and everything is allowed.

## The login screen

Choose who you are, and type your password. If there is only one account, it is
already chosen.

| To do this | With the mouse | With the keyboard |
|---|---|---|
| Choose an account | Click it | Arrow keys or its first letter, and then Enter |
| Log in | **Log in** | Enter |
| Choose another account | **Someone else** | Esc |
| Go to another button | | Tab, or the arrow keys |
| Restart, or shut down | The buttons at the bottom | |

After that, the [desktop](desktop.md) opens. Signing out comes back here.

To log in on the text screen, press any key while it says *Starting the login screen*,
or choose **Text screen**. That also happens by itself if there is no graphics mode.
Then type `desktop` to open the desktop.

## Commands

| Command | What it does |
|---|---|
| `whoami` | Show who is logged in |
| `logout` | Let someone else log in. On the desktop: **Sign out** |
| `passwd` | Change your password. Admins can also change someone else's: `passwd bob` |
| `users` | List the accounts |
| `adduser bob` | Make an account (admin only) |
| `deluser bob` | Delete an account, but keep its files (admin only) |

On the desktop, **Settings** has a page for this too: [Users](settings.md#users). Only
there can you make someone an admin later, or a normal user again.

## Who can use what

These rules are for the disk Folf-OS is installed on. Programs have the
permissions of the person who runs them.

| Place | Normal user | Admin |
|---|---|---|
| `/home/<your name>` | Everything | Everything |
| Other folders in `/home` | Nothing | Everything |
| `/boot` | Nothing | Everything, except the accounts file |
| Anywhere else, like `/programs` | Read and run | Everything |
| `ram:`, and other drives with FAT, exFAT or NTFS | Everything | Everything |
| Other drives with ext4 or Btrfs | What the drive says | Everything |

FAT has no place to store who owns a file, so permissions depend on the folder. If Folf-OS is
[installed on Btrfs](files-and-installer.md#which-format-to-install-on), both count: the folder, and
what the drive says.

### ext4 and Btrfs

These know who each file belongs to, and what others may do with it. The rules are the same as on
Linux. In `ls -l`, and in Properties of the file explorer, it looks like `rw-r--r--`: read, write
and run, for the owner, the group, and everyone else. A dash means no.

| Command | What it does |
|---|---|
| `ls -l` | Also show who can use the files, and who they belong to |
| `chmod 644 a.txt` | Set who can do what. Each digit is 4 for read, 2 for write and 1 for run, added up |
| `chown bob a.txt` | Give a file to someone (admin only) |

- Each account has a number, which is what the drive stores. The first one is 1000, as on most
  Linux PCs, so your files there are often yours here too. A number is never used again after
  its account is deleted.
- Number 0 is `root`, the admin of Linux.
- What you make is yours. What an admin makes belongs to whoever the folder belongs to, so that
  the owner of a Linux disk can use it there.
- Folf-OS looks into a file to see if it is a program. Linux asks for the permission to run it, so
  programs and scripts that Folf-OS saves get that by themselves.
- A file that nobody may write to is also protected from admins. Use `chmod` first.

## What this doesn't protect against

- **Seeing who has an account.** The login screen shows all names.
- **Another way of starting the computer.** The disk isn't encrypted. Anyone who
  can start the computer from the boot disc or another system can read it all.
- **Shared places.** Files on `ram:`, and on other drives with FAT, exFAT or NTFS, can be read by
  everyone, and stay there after you log out.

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
| `kernel/labels.c` | Links, owners and permissions for commands and programs |
| `kernel/login_screen.c` | The login screen |
| `kernel/account_call.c` | Lets Settings change accounts |
| `kernel/login.c` | Logging in on the text screen, and the commands |

- Passwords are never stored, only their hashes. The list is saved in a new file
  before the old one is deleted, so losing power can't lose it.
- Programs can't use the accounts file, not even those of an admin. They can ask the
  kernel to change an account, but only with the password of who is logged in. A wrong
  one takes 2 seconds, and programs in the background can't ask at all.
- **Code that uses a file for someone must call `permissions_check` first.** The
  file system itself doesn't check.
- Each installed disk has a random ID in `/boot/disk.id`, which GRUB gives to the
  kernel. Without it, someone could put their own Folf-OS files on another disk
  and trick the kernel into using the accounts there.
