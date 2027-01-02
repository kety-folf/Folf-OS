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

## Settings

Choose it in the menu, or type `settings`. Choose a page with a click, or with the arrow
keys and Enter:

| Page | | Who |
|---|---|---|
| **Network** | Automatic or manual address, IPv6, DNS, and the name of the computer. See [networking](networking.md). | Admins |
| **Firewall** | What may come in, and where programs can go. See [networking](networking.md#firewall). | Admins |
| **Background** | A color or a picture | Everyone, for themselves |
| **Screen size** | | Admins |
| **Swap file** | Use the disk when the memory is full. See [memory](memory-and-crashes.md#the-swap-file). | Admins |
| **Mouse** | Speed, direction of the wheel, and left-handed | Everyone, for themselves |
| **Sound** | The volume, and a test. See [sound](sound.md). | Everyone, for themselves |
| **Users** | Accounts and passwords | Everyone for themselves, and admins for all |
| **Updates** | Look for a new version, or go back to the one before | Admins |
| **Disks** and **PC info** | Open those programs | |

## The background

Open **Background**, and click a color or **Picture...**. With a picture,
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
mouse_speed 3
mouse_wheel other
mouse_hand left
volume 70
```

The picture itself isn't copied, so keep the file. If it is gone, you get the color.
In portable mode this file is on `ram:`, so it is lost at shutdown.

## The size of the screen

Open **Screen size**, and choose one with a click or the
arrow keys and Enter. Only admins can, because it is for everyone.

The new size is tried first. If you can't see the question whether to keep it, wait:
after 20 seconds the old size is back. With UEFI it can't change while Folf-OS runs,
so you have to restart the computer.

It is saved in `/boot/screen.txt`, such as `1920x1080`. If your screen shows nothing
after all, start from the boot disc, choose portable and type `rm hd0:/boot/screen.txt`.
In portable mode the size is forgotten at shutdown, and with UEFI it can't be changed.

## The mouse

Speed 3 is the normal one. **Reversed** makes the wheel move the text the other way, as on
a phone. **Right button** swaps the two buttons, for your left hand. It works at once, and is
saved in the same `settings.txt`. What is normal has no line there.

## Users

Open **Users**. Everyone can change their own password there. An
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
background, the mouse and the volume.

| File | Job |
|---|---|
| `programs/built_in/` | The two programs |
| `programs/built_in/settings/` | Each page of Settings |
| `programs/lib/settings_file.c` | Reads and changes `settings.txt` |
| `programs/lib/mouse_options.c`, `sound_options.c`, `network.c` | The mouse, the volume and the network |
| `programs/lib/png.c`, `inflate.c`, `jpeg.c`, `bmp.c` | Read each kind of file |
| `programs/lib/picture.c` | Chooses the right one, and makes pictures bigger or smaller |
| `programs/lib/background.c` | The color, and where the picture goes |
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
