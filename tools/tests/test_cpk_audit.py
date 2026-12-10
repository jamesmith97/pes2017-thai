#!/usr/bin/env python3
"""Regression tests for the CPK outer-header audit."""
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
AUDIT = ROOT / "tools" / "cpk_audit.py"

SECTOR = 2048
MAGIC = b"MICROSOFT*XBOX*MEDIA"


def make_entry(name, sector, size):
    raw = name.encode("ascii")
    entry = struct.pack("<HHIIBB", 0, 0, sector, size, 0x80, len(raw)) + raw
    return entry + b"\xff" * ((-len(entry)) % 4)


def make_iso(path, cpk_header=b"CPK "):
    image = bytearray(36 * SECTOR)
    descriptor = memoryview(image)[32 * SECTOR:33 * SECTOR]
    descriptor[:20] = MAGIC
    descriptor[0x7EC:0x800] = MAGIC
    struct.pack_into("<II", descriptor, 0x14, 33, 24)
    root = memoryview(image)[33 * SECTOR:33 * SECTOR + 24]
    entry = make_entry("DATA.CPK", 34, 16)
    root[:len(entry)] = entry
    image[34 * SECTOR:34 * SECTOR + 16] = cpk_header + bytes(12)
    path.write_bytes(image)


class CpkAuditTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.image = pathlib.Path(self.temp.name) / "test.iso"

    def tearDown(self):
        self.temp.cleanup()

    def run_audit(self):
        return subprocess.run(
            [sys.executable, str(AUDIT), str(self.image)],
            text=True, capture_output=True, check=False,
        )

    def test_valid_outer_signature_passes(self):
        make_iso(self.image)
        result = self.run_audit()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("1 CPK files; 1 signature OK; 0 failed", result.stdout)

    def test_invalid_outer_signature_fails(self):
        make_iso(self.image, b"NOPE")
        result = self.run_audit()
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("BAD_SIGNATURE", result.stdout)

    def test_cpk_smaller_than_minimum_header_fails(self):
        make_iso(self.image)
        # XDVDFS directory entry stores file size at byte offset 8.
        with self.image.open("r+b") as stream:
            stream.seek(33 * SECTOR + 8)
            stream.write(struct.pack("<I", 8))
        result = self.run_audit()
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("INVALID_BOUNDS_OR_SIZE", result.stdout)

    def test_image_without_cpk_fails(self):
        make_iso(self.image)
        # Replace the only file's extension in the directory entry.
        with self.image.open("r+b") as stream:
            stream.seek(33 * SECTOR + 14)
            stream.write(b"DATA.BIN")
        result = self.run_audit()
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("0 CPK files", result.stdout)


if __name__ == "__main__":
    unittest.main()
