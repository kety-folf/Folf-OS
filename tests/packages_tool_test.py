"""Tests for tools/packages.py. Run: python tests/packages_tool_test.py"""
import hashlib
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import packages

PASSWORD = "only for tests"


class PackagesTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        folder = pathlib.Path(temporary.name)
        self.header = folder / "package_key.h"
        self.header.write_text(packages.KEY_HEADER.read_text(encoding="utf-8"), encoding="utf-8")
        self.key_path = folder / "keys" / "key.pem"
        self.programs = folder / "programs"
        self.programs.mkdir()
        self.site = folder / "site"
        self.site.mkdir()
        packages.make_key(self.key_path, self.header, PASSWORD)
        self.key = packages.load_key(self.key_path, PASSWORD)
        self.program("hello", b"one")
        self.names("hello 1.0 Says hello")

    def program(self, name, data):
        (self.programs / name).write_bytes(b"\x7fELF" + data)

    def names(self, *lines):
        (self.site / "programs.txt").write_text("\n".join(lines), encoding="utf-8")

    def build(self):
        return packages.build(self.site, self.programs, self.key, self.header)

    def test_key(self):
        self.assertEqual(packages.read_header_key(self.header), packages.public_bytes(self.key))
        self.assertIn("ENCRYPTED", self.key_path.read_text())
        with self.assertRaisesRegex(packages.Problem, "already exists"):
            packages.make_key(self.key_path, self.header, PASSWORD)
        with self.assertRaisesRegex(packages.Problem, "Wrong password"):
            packages.load_key(self.key_path, "something else")
        with self.assertRaisesRegex(packages.Problem, "outside"):
            packages.make_key(packages.FOLDER / "test-key.pem", self.header, PASSWORD)

    def test_list_is_signed(self):
        self.assertEqual(self.build(), (1, 1))
        first, second, signed = (self.site / "packages.txt").read_bytes().split(b"\n", 2)
        self.assertEqual(first, b"folf-packages 1")
        self.key.public_key().verify(bytes.fromhex(second.split()[1].decode()), signed)
        file_hash = hashlib.sha256(b"\x7fELFone").hexdigest()
        self.assertEqual(signed.decode(), f"number 1\npackage hello 1.0 7 {file_hash} Says hello\n")
        self.assertEqual((self.site / "files" / file_hash).read_bytes(), b"\x7fELFone")

    def test_new_versions(self):
        self.build()
        self.assertEqual(self.build(), (2, 1))
        self.program("hello", b"two")
        with self.assertRaisesRegex(packages.Problem, "new version"):
            self.build()
        self.names("hello 1.1 Says hello")
        self.assertEqual(self.build(), (3, 1))
        self.assertEqual(len(list((self.site / "files").iterdir())), 2) # and the last one
        self.assertEqual(self.build(), (4, 1))
        self.assertEqual(len(list((self.site / "files").iterdir())), 1)

    def test_wrong_key(self):
        other = packages.Ed25519PrivateKey.generate()
        with self.assertRaisesRegex(packages.Problem, "not the key"):
            packages.build(self.site, self.programs, other, self.header)

    def system(self, number, version="1.0", kernel_number=None, key=None, about="Adds a clock"):
        folder = self.site.parent
        (folder / "version.h").write_text(f'#define SYSTEM_NUMBER {number}\n#define SYSTEM_VERSION "{version}"\n')
        kernel = b"\x7fELF" + f"Folf-OS version {version}, number {kernel_number or number}\n".encode()
        (folder / "kernel.bin").write_bytes(kernel + (key or packages.public_bytes(self.key)))
        return packages.build_system(self.site, folder / "kernel.bin", about, self.key, self.header, folder / "version.h")

    def test_system(self):
        self.build()
        self.assertEqual(self.system(1), ("1.0", 1))
        first, second, signed = (self.site / "system.txt").read_bytes().split(b"\n", 2)
        self.key.public_key().verify(bytes.fromhex(second.split()[1].decode()), signed)
        file_hash = packages.read_system(self.site)[1]
        self.assertEqual(hashlib.sha256((self.site / "files" / file_hash).read_bytes()).hexdigest(), file_hash)
        self.assertEqual(self.system(1), ("1.0", 1))
        with self.assertRaisesRegex(packages.Problem, "already offered"):
            self.system(1, "1.1")
        self.assertEqual(self.system(2, "1.1"), ("1.1", 2))
        with self.assertRaisesRegex(packages.Problem, "already offered"):
            self.system(1)
        with self.assertRaisesRegex(packages.Problem, "Build Folf-OS again"):
            self.system(3, kernel_number=2)
        with self.assertRaisesRegex(packages.Problem, "your key"):
            self.system(3, key=bytes(32))
        with self.assertRaises(packages.Problem):
            self.system(3, about="two\nlines")

        # neither command may delete the other's files
        self.build()
        self.build()
        self.system(3, "1.2")
        names = {path.name for path in (self.site / "files").iterdir()}
        self.assertLessEqual({packages.read_system(self.site)[1]} | {h for _, h in packages.read_old_list(self.site)[1].values()}, names)

    def test_mistakes(self):
        for line in ["hello 1.0", "Hello 1.0 x", "../hello 1.0 x", "toolongname 1.0 x", "hello v1 x", "hello 1.0 caf\u00e9",
                     "hello 1.0 " + "x" * 46, "missing 1.0 x", "hello 1.0 x\nhello 1.1 x"]:
            self.names(line)
            with self.subTest(line), self.assertRaises(packages.Problem):
                self.build()
        self.assertFalse((self.site / "packages.txt").exists())


if __name__ == "__main__":
    unittest.main()
