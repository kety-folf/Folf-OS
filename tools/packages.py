"""Make signed packages for Folf-OS. Runs on your own computer, not in Folf-OS.

    python tools/packages.py key           make your signing key (only once)
    python tools/packages.py build <site>  build the package site in a folder
    python tools/packages.py system <site> "Adds a clock"
                                           offer this Folf-OS as an update

See docs/packages.md. Needs: pip install cryptography
"""
import argparse
import getpass
import hashlib
import html
import pathlib
import re
import sys

try:
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
except ImportError:
    sys.exit("This needs the cryptography library. Install it with: pip install cryptography")

FOLDER = pathlib.Path(__file__).resolve().parent.parent
KEY_HEADER = FOLDER / "src" / "intf" / "package_key.h"
PROGRAMS = FOLDER / "build" / "programs"
KERNEL = FOLDER / "dist" / "x86_64" / "kernel.bin"
VERSION_HEADER = FOLDER / "src" / "intf" / "version.h"
DEFAULT_KEY = pathlib.Path.home() / ".folf-os" / "package-key.pem"

# The same limits as in package_list.h
MAX_PACKAGES = 100
MAX_SIZE = 16 * 1024 * 1024
NAME = re.compile(r"[a-z][a-z0-9]{0,7}")
VERSION = re.compile(r"[0-9][0-9a-z.]{0,7}")
DESCRIPTION = re.compile(r"[ -~]{1,45}")
ABOUT = re.compile(r"[ -~]{1,70}")
FILE_NAME = re.compile(r"[0-9a-f]{64}")


class Problem(Exception):
    pass


# ---- Keys ----

def public_bytes(private_key):
    return private_key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)


def read_header_key(header):
    numbers = re.search(r"package_key\[32\] = \{(.*?)\}", header.read_text(encoding="utf-8"), re.S)
    return bytes(int(number, 16) for number in re.findall(r"0x([0-9a-f]{2})", numbers.group(1)))


def write_header_key(header, key):
    lines = [" ".join(f"0x{byte:02x}," for byte in key[i:i + 16]) for i in (0, 16)]
    text = header.read_text(encoding="utf-8")
    text = re.sub(r"(package_key\[32\] = \{).*?\}", lambda match: match.group(1) + "\n    " + "\n    ".join(lines) + "\n}", text, flags=re.S)
    header.write_text(text, encoding="utf-8")


def make_key(key_path, header, password):
    if key_path.exists():
        raise Problem(f"{key_path} already exists. Without that key you can't sign for existing Folf-OS systems, so it is never replaced.")
    if FOLDER in key_path.resolve().parents:
        raise Problem("Keep the key outside the Folf-OS folder, or it could end up on GitHub.")

    private_key = Ed25519PrivateKey.generate()
    data = private_key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
        serialization.BestAvailableEncryption(password.encode()))
    key_path.parent.mkdir(parents=True, exist_ok=True)
    with open(key_path, "xb") as file:
        file.write(data)
    write_header_key(header, public_bytes(private_key))


def load_key(key_path, password):
    if not key_path.exists():
        raise Problem(f"There is no key at {key_path}. Make one with: python tools/packages.py key")
    try:
        return serialization.load_pem_private_key(key_path.read_bytes(), password.encode())
    except ValueError:
        raise Problem("Wrong password")


# ---- Packages ----

def read_programs(site):
    """Read programs.txt: a name, a version and a description on each line."""
    path = site / "programs.txt"
    if not path.exists():
        raise Problem(f"Make {path} first, with a line like this for each program:\nhello 1.0 Says hello")

    programs = []
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        words = line.split(maxsplit=2)
        if len(words) < 3:
            raise Problem(f"programs.txt line {number}: needs a name, a version and a description")
        name, version, description = words[0], words[1], words[2].strip()
        if not NAME.fullmatch(name):
            raise Problem(f"programs.txt line {number}: a name has up to 8 small letters and numbers, starting with a letter")
        if not VERSION.fullmatch(version):
            raise Problem(f"programs.txt line {number}: a version is up to 8 characters, like 1.0")
        if not DESCRIPTION.fullmatch(description):
            raise Problem(f"programs.txt line {number}: a description has up to 45 plain characters")
        if name in (program[0] for program in programs):
            raise Problem(f"programs.txt line {number}: {name} is there twice")
        programs.append((name, version, description))

    if len(programs) > MAX_PACKAGES:
        raise Problem(f"There can be at most {MAX_PACKAGES} packages")
    return programs


def read_old_list(site):
    """Get the number and packages (name: version, hash) of the list made last time."""
    path = site / "packages.txt"
    if not path.exists():
        return 0, {}

    number, packages = 0, {}
    for line in path.read_text(encoding="utf-8").splitlines():
        words = line.split()
        if words[0] == "number":
            number = int(words[1])
        elif words[0] == "package":
            packages[words[1]] = (words[2], words[4])
    return number, packages


def read_system(site):
    """Get the number and hash of the Folf-OS that is offered now."""
    path = site / "system.txt"
    if not path.exists():
        return 0, None
    text = path.read_text(encoding="utf-8")
    return int(re.search(r"^system (\d+)$", text, re.M).group(1)), re.search(r"^kernel \d+ ([0-9a-f]{64})$", text, re.M).group(1)


def clean_files(folder, keep):
    for path in folder.iterdir():
        if FILE_NAME.fullmatch(path.name) and path.name not in keep:
            path.unlink()


def check_key(private_key, header):
    if public_bytes(private_key) != read_header_key(header):
        raise Problem("This is not the key that is built into Folf-OS (src/intf/package_key.h)")


def build(site, programs_folder, private_key, header):
    check_key(private_key, header)
    old_number, old = read_old_list(site)
    lines, files, rows = [], {}, []
    for name, version, description in read_programs(site):
        path = programs_folder / name
        if not path.exists():
            raise Problem(f"{path} doesn't exist. Build Folf-OS first.")
        data = path.read_bytes()
        if data[:4] != b"\x7fELF" or len(data) > MAX_SIZE:
            raise Problem(f"{path} is not a program for Folf-OS")

        file_hash = hashlib.sha256(data).hexdigest()
        if name in old and old[name][0] == version and old[name][1] != file_hash:
            raise Problem(f"{name} has changed, so give it a new version in programs.txt")
        files[file_hash] = data
        lines.append(f"package {name} {version} {len(data)} {file_hash} {description}\n")
        rows.append(f"<tr><td>{name}</td><td>{version}</td><td>{html.escape(description)}</td></tr>")

    # Folf-OS refuses a list with a lower number than one it has seen
    signed = (f"number {old_number + 1}\n" + "".join(lines)).encode()
    signature = private_key.sign(signed).hex()

    folder = site / "files"
    folder.mkdir(parents=True, exist_ok=True)
    for file_hash, data in files.items():
        (folder / file_hash).write_bytes(data)
    # keep the last versions a little longer, for systems that just got the old list
    clean_files(folder, set(files) | {file_hash for _, file_hash in old.values()} | {read_system(site)[1]})

    (site / "packages.txt").write_bytes(f"folf-packages 1\nsignature {signature}\n".encode() + signed)
    (site / ".nojekyll").write_bytes(b"") # GitHub Pages must not change anything
    (site / ".gitattributes").write_bytes(b"* -text\n") # and neither must git
    (site / "index.html").write_text("<!DOCTYPE html>\n<meta charset=\"utf-8\">\n<title>Folf-OS packages</title>\n"
        "<h1>Folf-OS packages</h1>\n<p>In Folf-OS, type <code>pkg install</code> and a name.</p>\n"
        "<table>\n" + "\n".join(rows) + "\n</table>\n", encoding="utf-8")
    return old_number + 1, len(lines)


# ---- Folf-OS itself ----

def build_system(site, kernel, about, private_key, header, version_header):
    check_key(private_key, header)
    if not ABOUT.fullmatch(about):
        raise Problem("The description has up to 70 plain characters")

    text = version_header.read_text(encoding="utf-8")
    number = int(re.search(r"#define SYSTEM_NUMBER (\d+)", text).group(1))
    version = re.search(r'#define SYSTEM_VERSION "([^"]*)"', text).group(1)
    if not VERSION.fullmatch(version):
        raise Problem("SYSTEM_VERSION is up to 8 characters, like 1.0")

    # A mistake here would reach everyone, so make sure this is the right file.
    data = kernel.read_bytes()
    if data[:4] != b"\x7fELF" or len(data) > MAX_SIZE:
        raise Problem(f"{kernel} is not Folf-OS")
    if f"Folf-OS version {version}, number {number}\0".encode() not in data and f"Folf-OS version {version}, number {number}\n".encode() not in data:
        raise Problem(f"{kernel} is not version {version}, number {number}. Build Folf-OS again.")
    if public_bytes(private_key) not in data:
        raise Problem(f"{kernel} doesn't have your key, so it could never be updated again")

    file_hash = hashlib.sha256(data).hexdigest()
    old_number, old_hash = read_system(site)
    if number < old_number or (number == old_number and file_hash != old_hash):
        raise Problem(f"Number {old_number} is already offered. Raise SYSTEM_NUMBER in src/intf/version.h and build again.")

    signed = f"system {number}\nversion {version}\nkernel {len(data)} {file_hash}\nabout {about}\n".encode()
    folder = site / "files"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / file_hash).write_bytes(data)
    clean_files(folder, {file_hash, old_hash} | {package_hash for _, package_hash in read_old_list(site)[1].values()})
    (site / "system.txt").write_bytes(f"folf-system 1\nsignature {private_key.sign(signed).hex()}\n".encode() + signed)
    return version, number


# ---- Commands ----

def main():
    parser = argparse.ArgumentParser(description="Make signed packages for Folf-OS")
    parser.add_argument("--key", type=pathlib.Path, default=DEFAULT_KEY, help="where your private key is")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("key", help="make your signing key")
    build_parser = commands.add_parser("build", help="build the package site")
    build_parser.add_argument("site", type=pathlib.Path, help="folder with programs.txt")
    system_parser = commands.add_parser("system", help="offer this Folf-OS as an update")
    system_parser.add_argument("site", type=pathlib.Path, help="folder with programs.txt")
    system_parser.add_argument("about", help="what is new, in a few words")
    arguments = parser.parse_args()

    if arguments.command == "key":
        password = getpass.getpass("Choose a password for the key: ")
        if len(password) < 8:
            raise Problem("Use at least 8 characters")
        if getpass.getpass("Same password again: ") != password:
            raise Problem("The passwords are not the same")
        make_key(arguments.key, KEY_HEADER, password)
        print(f"Your private key is in {arguments.key}")
        print("Make a backup of it, and never share it or put it on GitHub.")
        print("The public key is now in src/intf/package_key.h. Build and install Folf-OS again to use it.")
    elif arguments.command == "system":
        private_key = load_key(arguments.key, getpass.getpass("Password of the key: "))
        version, number = build_system(arguments.site, KERNEL, arguments.about, private_key, KEY_HEADER, VERSION_HEADER)
        print(f"Folf-OS {version}, number {number}, is ready in {arguments.site}")
    else:
        private_key = load_key(arguments.key, getpass.getpass("Password of the key: "))
        number, count = build(arguments.site, PROGRAMS, private_key, KEY_HEADER)
        print(f"Made list {number} with {count} packages in {arguments.site}")


if __name__ == "__main__":
    try:
        main()
    except Problem as problem:
        sys.exit(str(problem))
