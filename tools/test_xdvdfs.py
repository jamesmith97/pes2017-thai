#!/usr/bin/env python3
"""Regression tests for the small XDVDFS reader used by the iOS installer."""
import os
import struct
import tempfile
import unittest

try:
    from .xdvdfs import MAGIC, SECTOR, XDvdFs
except ImportError:  # Allow running this file directly from tools/.
    from xdvdfs import MAGIC, SECTOR, XDvdFs


class XDvdFsTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.image = os.path.join(self.temp.name, "synthetic.xiso")

    def tearDown(self):
        self.temp.cleanup()

    def make_image(self, root_sector=40, root_size=SECTOR, left=16, right=32):
        image = bytearray(52 * SECTOR)
        descriptor = 32 * SECTOR
        image[descriptor:descriptor + 20] = MAGIC
        image[descriptor + 0x7EC:descriptor + 0x800] = MAGIC
        struct.pack_into("<II", image, descriptor + 0x14, root_sector, root_size)

        if root_size:
            table = bytearray([0xFF]) * root_size
            # Root file at offset 0.
            root_name = b"ROOT.BIN"
            struct.pack_into("<HHIIBB", table, 0, left, right, 48, 5, 0x80, len(root_name))
            table[14:14 + len(root_name)] = root_name

            # Left child file at byte offset 64 (16 DWORDs).
            child_name = b"CHILD.BIN"
            struct.pack_into("<HHIIBB", table, 64, 0, 0xFFFF, 49, 6, 0x80, len(child_name))
            table[78:78 + len(child_name)] = child_name

            # Right child is an explicitly empty subdirectory.
            empty_name = b"EMPTY"
            struct.pack_into("<HHIIBB", table, 128, 0xFFFF, 0, 0, 0, 0x10, len(empty_name))
            table[142:142 + len(empty_name)] = empty_name
            offset = root_sector * SECTOR
            image[offset:offset + root_size] = table

        with open(self.image, "wb") as stream:
            stream.write(image)
        return self.image

    def test_walks_left_and_right_children_and_empty_subdirectory(self):
        fs = XDvdFs(self.make_image())
        try:
            entries = list(fs.walk())
        finally:
            fs.f.close()

        names = {entry[0] for entry in entries}
        self.assertEqual(names, {"ROOT.BIN", "CHILD.BIN", "EMPTY/"})

    def test_zero_and_ffff_child_pointers_are_null(self):
        fs = XDvdFs(self.make_image(left=0, right=0xFFFF))
        try:
            entries = list(fs.walk())
        finally:
            fs.f.close()

        self.assertEqual([entry[0] for entry in entries], ["ROOT.BIN"])

    def test_duplicate_btree_pointer_is_rejected(self):
        fs = XDvdFs(self.make_image(left=16, right=16))
        try:
            with self.assertRaisesRegex(RuntimeError, "cyclic or duplicate B-tree entry"):
                list(fs.walk())
        finally:
            fs.f.close()

    def test_out_of_range_btree_pointer_is_rejected(self):
        fs = XDvdFs(self.make_image(left=600, right=0))
        try:
            with self.assertRaisesRegex(RuntimeError, "out-of-range B-tree pointer"):
                list(fs.walk())
        finally:
            fs.f.close()

    def test_empty_root_volume_is_valid_but_contains_no_entries(self):
        fs = XDvdFs(self.make_image(root_sector=0, root_size=0))
        try:
            self.assertEqual(list(fs.walk()), [])
        finally:
            fs.f.close()


if __name__ == "__main__":
    unittest.main()
