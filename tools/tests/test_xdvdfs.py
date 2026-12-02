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
        struct.pack_into("<II", vd, 0x14, 33, 40)
        vd[0x7EC:0x800] = MAGIC

        # The root's right child is at DWORD offset 5 (byte offset 20).
        # Zero is used for absent child pointers in retail XDVDFS images.
        root = memoryview(data)[33 * SECTOR:33 * SECTOR + 40]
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



class XdvdfsAdditionalValidationTests(unittest.TestCase):
    def make_image(self, root_sector=40, root_size=SECTOR, left=16, right=32):
        data = bytearray(52 * SECTOR)
        descriptor = 32 * SECTOR
        data[descriptor:descriptor + 20] = MAGIC
        data[descriptor + 0x7EC:descriptor + 0x800] = MAGIC
        struct.pack_into("<II", data, descriptor + 0x14, root_sector, root_size)
        if root_size:
            table = bytearray([0xFF]) * root_size
            root = make_entry(left, right, 48, 5, 0x80, "ROOT.BIN")
            child = make_entry(0, 0xFFFF, 49, 6, 0x80, "CHILD.BIN")
            empty = make_entry(0xFFFF, 0, 0, 0, 0x10, "EMPTY")
            table[:len(root)] = root
            table[64:64 + len(child)] = child
            table[128:128 + len(empty)] = empty
            start = root_sector * SECTOR
            data[start:start + root_size] = table
        self.image.write_bytes(data)
        return self.image

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.image = pathlib.Path(self.temp.name) / "validation.iso"

    def tearDown(self):
        self.temp.cleanup()

    def test_walks_multiple_btree_children_and_empty_subdirectory(self):
        fs = XDvdFs(str(self.make_image()))
        try:
            entries = list(fs.walk())
            self.assertEqual({row[0] for row in entries},
                             {"ROOT.BIN", "CHILD.BIN", "EMPTY/"})
        finally:
            fs.f.close()

    def test_zero_and_ffff_child_pointers_are_null(self):
        fs = XDvdFs(str(self.make_image(left=0, right=0xFFFF)))
        try:
            self.assertEqual([row[0] for row in fs.walk()], ["ROOT.BIN"])
        finally:
            fs.f.close()

    def test_duplicate_btree_pointer_is_rejected(self):
        fs = XDvdFs(str(self.make_image(left=16, right=16)))
        try:
            with self.assertRaisesRegex(RuntimeError, "cyclic or duplicate B-tree entry"):
                list(fs.walk())
        finally:
            fs.f.close()

    def test_out_of_range_btree_pointer_is_rejected(self):
        fs = XDvdFs(str(self.make_image(left=600, right=0)))
        try:
            with self.assertRaisesRegex(RuntimeError, "out-of-range B-tree pointer"):
                list(fs.walk())
        finally:
            fs.f.close()

    def test_empty_root_volume_is_valid(self):
        fs = XDvdFs(str(self.make_image(root_sector=0, root_size=0)))
        try:
            self.assertEqual(list(fs.walk()), [])
        finally:
            fs.f.close()


if __name__ == "__main__":
    unittest.main()
