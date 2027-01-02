#!/usr/bin/env python3
# Makes the drives for tests/other_test.c. They are in the repository, so this is only needed
# to change them. It needs Linux, root, btrfs-progs and ntfs-3g:
#
#   sudo python3 tests/drives/make.py

import os, random, struct, subprocess, sys, tempfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
JUNCTION = 0xA0000003
SYMLINK = 0xA000000C
WORDS = 30  # fewer make smaller files


def run(*command):
    subprocess.run(command, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def text(seed, size):
    rng = random.Random(seed)
    words = [bytes(rng.choice(b"abcdefghijklmnopqrstuvwxyz") for _ in range(rng.randint(2, 9))) for _ in range(WORDS)]
    data = bytearray()
    while len(data) < size:
        data += rng.choice(words) + (b"\n" if rng.random() < 0.1 else b" ")
    return bytes(data[:size])


def noise(seed, size):
    return random.Random(seed).randbytes(size)


def write(path, data, date=None):
    with open(path, "wb") as file:
        file.write(data)
    if date is not None:
        os.utime(path, (date, date))


def write_link(path, tag, target):
    # a "junction" of Windows, or its symbolic link
    wide = target.encode("utf-16-le")
    names = struct.pack("<HHHH", 0, len(wide), len(wide) + 2, len(wide)) + (struct.pack("<I", 0) if tag == SYMLINK else b"")
    data = names + wide + b"\0\0" + wide + b"\0\0"
    os.setxattr(path, "system.ntfs_reparse_data", struct.pack("<IHH", tag, len(data), 0) + data)


# Files that are the same on all drives. Returns what can't be seen from Linux.
def fill(top, kind, size=1):
    special = {}
    os.makedirs(top + "/folder/inside")
    os.makedirs(top + "/empty folder")
    write(top + "/empty", b"", 1000000000)
    write(top + "/small.txt", b"Hello from Linux\n", 1234567890)
    write(top + "/folder/inside/deep.txt", b"deep\n", 4000000000)
    for length in (59, 60, 61, 100, 150, 511, 512, 513, 2000, 4095, 4096, 4097):
        write(f"{top}/folder/{length} bytes", text(length, length), 1500000000 + length)
    write(top + "/text", text(1, 40000 * size), 1600000000)
    write(top + "/noise", noise(2, 9000 * size), 1700000000)
    write(top + "/zeros", bytes(200000), 1700000001)
    write(top + "/mixed", text(3, 9000) + bytes(70000) + noise(4, 5000) + b"ab" * 30000 + text(5, 777), 1700000002)
    write(top + "/" + "n" * 251 + ".txt", b"long name", 1700000003)
    write(top + "/caf\u00e9 \u65e5\u672c \U0001F98A.txt", b"other letters", 1700000004)
    write(top + "/Case", b"with a capital letter", 1700000005)
    if kind != "NTFS":
        write(top + "/case", b"without", 1700000006)
        write(top + "/before 1970", b"old", -5)
        os.symlink("../small.txt", top + "/folder/link")
        os.symlink("/" + "far/" * 50 + "away", top + "/long link")
        os.mkfifo(top + "/pipe")  # not shown
    else:
        os.mkdir(top + "/junction")
        write_link(top + "/junction", JUNCTION, "C:\\Users")
        special["/junction"] = ("f", b"C:\\Users")
        write(top + "/symlink", b"")
        write_link(top + "/symlink", SYMLINK, "folder\\inside")
        special["/symlink"] = ("f", b"folder\\inside")
        write(top + "/in the cloud", noise(6, 3000))
        os.setxattr(top + "/in the cloud", "system.ntfs_reparse_data", struct.pack("<IHH", 0x9000001A, 4, 0) + b"abcd")
        special["/in the cloud"] = ("x", b"")
    os.link(top + "/small.txt", top + "/folder/the same")

    # a file with holes
    with open(top + "/holes", "wb") as file:
        for place in (0, 100000, 700000, 1500000 * size):
            file.seek(place)
            file.write(text(place, 3000))
        file.truncate(2000000 * size)
    os.utime(top + "/holes", (1700000007, 1700000007))

    # files in many pieces
    with open(top + "/pieces 1", "wb", 0) as first, open(top + "/pieces 2", "wb", 0) as second:
        for i in range(30 * size):
            first.write(text(i, 5000))
            second.write(noise(i, 300))
            os.fsync(first.fileno())
            os.fsync(second.fileno())

    os.mkdir(top + "/many")
    for i in range(300 * size):
        write(f"{top}/many/file number {i}", b"%d\n" % i, 1600000000 + i)
    for i in range(0, 300 * size, 3):
        os.remove(f"{top}/many/file number {i}")
    return special


def make_list(top, kind, special, free):
    lines = []

    def add(folder):
        for name in sorted(os.listdir(folder)):
            path = folder + "/" + name
            short = path[len(top):]
            info = os.lstat(path)
            shown = "".join(letter if " " <= letter < "\x7f" else "?" for letter in short)
            date = info.st_mtime_ns // 10**9
            if kind == "Btrfs" and info.st_ino == 2:
                date = 0  # a copy of a folder with a subvolume in it
            if short in special:
                how, data = special[short]
            elif os.path.islink(path):
                how, data = "f", os.readlink(path).encode()
            elif os.path.isdir(path):
                how, data = "d", b""
            elif os.path.isfile(path):
                how, data = "f", open(path, "rb").read()
                assert len(data) == info.st_size
            else:
                continue
            lines.append(f"{how} {len(data)} {date} {zlib.crc32(data):x} {shown}")
            if how == "d":
                add(path)

    add(top)
    return f"{kind} {free}\n" + "\n".join(lines) + "\n"


def get_free(top):
    info = os.statvfs(top)
    return info.f_bfree * info.f_frsize // 2**20


# Make a drive, mount it, and let more() add things.
def make(image, kind, megabytes, options, mount_options="", size=1, more=None, free=True, fill_it=True):
    with open(image, "wb") as file:
        file.truncate(megabytes * 2**20)
    if kind == "ext4":
        run("mkfs.ext4", "-q", "-F", *options, image)
    elif kind == "NTFS":
        run("mkfs.ntfs", "-F", "-Q", *options, image)
    else:
        run("mkfs.btrfs", "-q", *options, image)

    with tempfile.TemporaryDirectory() as top:
        def mount(extra):
            if kind == "NTFS":
                run("ntfs-3g", "-o", "streams_interface=none" + extra, image, top)
            else:
                run("mount", "-t", kind.lower(), "-o", "loop" + extra, image, top)

        mount("," + mount_options if mount_options else "")
        try:
            special = fill(top, kind, size) if fill_it else {}
            if more:
                more(top, special)
            os.sync()
        finally:
            run("umount", top)
        mount(",ro")
        try:
            return make_list(top, kind, special, get_free(top) if free else "-")
        finally:
            run("umount", top)


# Only the sectors that have something in them
def pack(image, name, list_text=None):
    data = open(image, "rb").read()
    parts = []
    for i in range(0, len(data), 512):
        sector = data[i:i + 512]
        if sector != bytes(512) and (sector != b"\xff" * 512 or list_text is None):
            parts.append(struct.pack("<I", i // 512) + sector)
    room = b"".join(parts)
    packed = zlib.compress(room, 9)
    with open(f"{HERE}/{name}.drive", "wb") as file:
        file.write(struct.pack("<II", len(data) // 512, len(room)) + packed)
    if list_text is not None:
        with open(f"{HERE}/{name}.txt", "w", newline="\n") as file:
            file.write(list_text)
    print(name, len(packed), "bytes")


def add_ntfs(top, special):
    os.mkdir(top + "/packed")
    os.setxattr(top + "/packed", "system.ntfs_attrib", struct.pack("<I", 0x810))
    write(top + "/packed/text", text(7, 150000))
    write(top + "/packed/mixed", text(8, 70000) + bytes(140000) + noise(9, 20000) + b"x" * 70001)


def add_btrfs(top, special):
    for way in ("zlib", "lzo", "zstd"):
        os.mkdir(f"{top}/{way}")
        run("btrfs", "property", "set", f"{top}/{way}", "compression", way)
        write(f"{top}/{way}/text", text(10, 150000))
        write(f"{top}/{way}/small", b"0123456789" * 100)
        write(f"{top}/{way}/mixed", text(11, 70000) + b"y" * 200000 + text(12, 999))
    run("btrfs", "subvolume", "create", top + "/volume")
    write(top + "/volume/in it", b"in a subvolume\n")
    run("btrfs", "subvolume", "snapshot", top + "/volume", top + "/volume/copy")
    run("btrfs", "subvolume", "snapshot", top + "/volume", top + "/second copy")
    write(top + "/volume/in it", b"changed\n")
    run("cp", "--reflink=always", top + "/text", top + "/shared")


# For tests/other_write_test.c
def add_ext4(top, special):
    top += "/ext4 only"
    os.mkdir(top)
    os.mkdir(top + "/many")  # enough for an index
    for i in range(600):
        write(f"{top}/many/{i:03} {'name' * (i % 9)}", b"%d" % i if i % 50 == 0 else b"")
    os.link(top + "/many/100 name", top + "/second name")
    os.symlink("small.txt", top + "/link")
    os.symlink("folder/" * 20, top + "/long link")
    for name in ("a", "b", "c"):
        write(f"{top}/labels {name}", b"same labels\n")
        os.setxattr(f"{top}/labels {name}", "user.label", b"x" * 400)
    with open(top + "/holes", "wb") as file:
        for i in range(1, 30):
            file.seek(i * 20000)
            file.write(b"here")
    if subprocess.run(["fallocate", "-l", "300000", top + "/before"], stderr=subprocess.DEVNULL).returncode == 0:
        with open(top + "/before", "r+b") as file:
            file.seek(70000)
            file.write(b"here")


def main():
    with tempfile.TemporaryDirectory() as folder:
        image = folder + "/image"
        pack(image, "ext4", make(image, "ext4", 16, ["-b", "1024", "-I", "256", "-O", "inline_data"]))
        for name, options in (("ext4-new", ["-b", "1024"]), ("ext4-old", ["-b", "4096", "-O", "^metadata_csum,^orphan_file,^64bit,uninit_bg"]),
                              ("ext3", ["-b", "1024", "-O", "^extent,^metadata_csum,^orphan_file,^64bit,^huge_file,^flex_bg,^dir_nlink,^extra_isize", "-I", "128"])):
            make(image, "ext4", 64, options, more=add_ext4)
            pack(image, name)
        pack(image, "ntfs", make(image, "NTFS", 16, ["-c", "4096"], "compression", more=add_ntfs))
        pack(image, "btrfs", make(image, "Btrfs", 128, [], more=add_btrfs, free=False))


if __name__ == "__main__":
    main()
