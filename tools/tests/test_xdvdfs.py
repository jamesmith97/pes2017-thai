#!/usr/bin/env python3
"""Synthetic regression tests for the XDVDFS readers."""
import importlib.util
import pathlib
import struct
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from xdvdfs import XDvdFs

EXTRACTOR_PATH = ROOT / "tools" / "ios" / "xiso_extract.py"
SPEC = importlib.util.spec_from_file_location("xiso_extract", EXTRACTOR_PATH)
XISO = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(XISO)

SECTOR = 2048
MAGIC = b"MICROSOFT*XBOX*MEDIA"


def make_entry(left, right, sector, size, attr, name):
    raw_name = name.encode("ascii")
    entry = struct.pack("<HHIIBB", left, right, sector, size, attr, len(raw_name)) + raw_name
    return entry + b"\xff" * ((-len(entry)) % 4)


class XdvdfsPointerTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.image = pathlib.Path(self.temp.name) / "minimal.iso"
        data = bytearray(36 * SECTOR)

        # Volume descriptor at sector 32; root table at sector 33.
        vd = memoryview(data)[32 * SECTOR:33 * SECTOR]
        vd[:20] = MAGIC
        struct.pack_into("<II", vd, 0x14, 33, 36)
        vd[0x7EC:0x800] = MAGIC

        # The root's right child is at DWORD offset 5 (byte offset 20).
        # Zero is used for absent child pointers in retail XDVDFS images.
        root = memoryview(data)[33 * SECTOR:33 * SECTOR + 36]
        first = make_entry(0, 5, 34, 4, 0x80, "A.BIN")
        second = make_entry(0, 0, 35, 4, 0x80, "B.BIN")
        root[:len(first)] = first
        root[len(first):20] = b"\xff" * (20 - len(first))
        root[20:20 + len(second)] = second

        data[34 * SECTOR:34 * SECTOR + 4] = b"AAAA"
        data[35 * SECTOR:35 * SECTOR + 4] = b"BBBB"
        self.image.write_bytes(data)

    def tearDown(self):
        self.temp.cleanup()

    def test_zero_child_pointers_do_not_revisit_root(self):
        with XDvdFs(str(self.image)) as_unused if False else open(self.image, "rb"):
            pass
        fs = XDvdFs(str(self.image))
        try:
            entries = list(fs.walk())
            self.assertEqual([row[0] for row in entries], ["A.BIN", "B.BIN"])
            out = pathlib.Path(self.temp.name) / "B.BIN"
            fs.extract(entries[1][1], entries[1][2], str(out))
            self.assertEqual(out.read_bytes(), b"BBBB")
        finally:
            fs.f.close()

    def test_ios_extractor_finds_right_child(self):
        with self.image.open("rb") as f:
            found = XISO.find_partition(f)
            self.assertIsNotNone(found)
            base, sector, size = found
            entry = XISO.find_entry(f, base, sector, size, "B.BIN")
            self.assertIsNotNone(entry)
            self.assertEqual(entry[:2], (35, 4))

    def test_ffff_remains_a_valid_leaf_sentinel(self):
        # A single entry with 0xFFFF children is a valid leaf node.
        with self.image.open("r+b") as f:
            f.seek(33 * SECTOR)
            f.write(make_entry(0xFFFF, 0xFFFF, 34, 4, 0x80, "A.BIN"))
        fs = XDvdFs(str(self.image))
        try:
            entries = list(fs.walk())
            self.assertEqual([row[0] for row in entries], ["A.BIN"])
        finally:
            fs.f.close()


if __name__ == "__main__":
    unittest.main()
