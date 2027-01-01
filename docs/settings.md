# Pictures and Settings

Both are a part of Folf-OS, in the menu of the [desktop](desktop.md). They don't
work on the text screen.

## Pictures

Choose it in the menu, or type `pictures`, `pictures cat.png` or
`pictures hd1:/photos`. To get a picture from the web, use
`get https://example.com/cat.png`.

| To do this | Key | Button |
|---|---|---|
| Next picture in the folder, or the one before | N and P, Page Down and Page Up | **>** and **<** |
| Bigger or smaller | + and - | **+** and **-** |
| Show all of it | F | **Fit** |
| Real size | 1 | |
| Move a picture that is bigger than the window | Arrow keys | |
| Use it as the background | B | **Background** |
| Back to the list | Esc | **List** |

It reads PNG, JPEG (also progressive) and BMP files. What is see-through becomes
white. Photos are turned the way the camera was held.

## The background

Open **Settings** in the menu, and click a color or **Picture...**. With a picture,
choose how big it is:

| Size | |
|---|---|
| Fill | No edges, but some of the picture may be cut off |
| Fit | All of the picture. The edges have the last color you chose. |
| Center | Not bigger or smaller |

Choosing a color removes the picture. **Other color...** asks for 6 digits like on
web pages: `3B6EA5` is red 3B, green 6E and blue A5.

Everyone has their own background. It is in `settings.txt` in their home folder:

```
color 1F6F78
size fill
picture /home/kety/cat.png
```

The picture itself isn't copied, so keep the file. If it is gone, you get the color.
In portable mode this file is on `ram:`, so it is lost at shutdown.

## The size of the screen

Open **Settings**, then **Size of the screen...**, and choose one with a click or the
arrow keys and Enter. Only admins can, because it is for everyone.

The new size is tried first. If you can't see the question whether to keep it, wait:
after 20 seconds the old size is back. With UEFI it can't change while Folf-OS runs,
so you have to restart the computer.

It is saved in `/boot/screen.txt`, such as `1920x1080`. If your screen shows nothing
after all, start from the boot disc, choose portable and type `rm hd0:/boot/screen.txt`.
In portable mode the size is forgotten at shutdown, and with UEFI it can't be changed.

## Users

Open **Settings**, then **Users...**. Everyone can change their own password there. An
admin can choose someone with a click or the arrow keys, and then:

| Button | Key | |
|---|---|---|
| **Add...** | A | A new account |
| **Password...** | P | Give them a new password |
| **Delete...** | D | Delete the account. The files stay in `/home`. |
| **Make admin** or **Make normal user** | M | |

Each change asks for your own password, so nobody can do it while you are away from the
computer. You can't delete yourself or stop being an admin: another admin has to do that.
More about [accounts](accounts.md).

## How it works

Picture files often come from strangers, and reading them is complicated. That is
how many systems were broken into. So the kernel never does it: both are normal
programs, without any more permissions. If one goes wrong, only its window ends.
The kernel only gets pixels, and checks that there are enough of them.

They are inside the kernel file, so that an update brings them too. When the
desktop starts, it runs `settings apply`, which reads the file and sets the
background.

| File | Job |
|---|---|
| `programs/built_in/` | The two programs |
| `programs/built_in/settings/users.c` | The Users page |
| `programs/lib/png.c`, `inflate.c`, `jpeg.c`, `bmp.c` | Read each kind of file |
| `programs/lib/picture.c` | Chooses the right one, and makes pictures bigger or smaller |
| `programs/lib/background.c` | `settings.txt`, and where the picture goes |
| `programs/lib/window.c` | Buttons, clicks and pixels in a window |
| `programs/lib/folder.c` | The list to choose from |
| `kernel/built_in.c` | Finds the programs in the kernel file |
| `kernel/background.c` | Keeps the background and draws it |

## Limits

- A picture can have 60 million pixels, and each needs about 4 to 16 bytes of
  memory while it is open.
- GIF, WebP and JPEG with the colors of printers (CMYK) don't work.
- Color profiles in files are ignored.
- New files can only have short names like `cat.jpg`, so a downloaded picture
  can't end with `.jpeg`.
