#!/usr/bin/env python3
"""Copies one file out of an Xbox / Xbox 360 disc image (XDVDFS), without
extracting the rest -- for the build, which only needs default.xex.

    python3 -I tools/ios/xiso_extract.py <image.iso> default.xex <out file>

An Xbox 360 image keeps its game partition at a fixed offset that depends on
the disc format (XGD2, XGD3, or none for an already-trimmed XISO); each is
tried. Inside, the volume descriptor ("MICROSOFT*XBOX*MEDIA") at sector 32
names the root directory, and a directory is a binary tree of entries:

    u16 left, u16 right   (child offsets in 4-byte units; 0xFFFF = none)
    u32 sector, u32 size  (the entry's data)
    u8 attributes, u8 name length, name
"""
import os
import struct
import sys

SECTOR = 2048
MAGIC = b"MICROSOFT*XBOX*MEDIA"
PARTITIONS = [0, 0xFD90000, 0x2080000, 0x18300000, 0x18310000]


def find_partition(f):
    image_size = os.fstat(f.fileno()).st_size
    for base in PARTITIONS:
        descriptor_at = base + 32 * SECTOR
        if descriptor_at + SECTOR > image_size:
            continue
        f.seek(descriptor_at)
        vd = f.read(SECTOR)
        if len(vd) != SECTOR or vd[:20] != MAGIC or vd[-20:] != MAGIC:
            continue
        root_sector, root_size = struct.unpack_from("<II", vd, 0x14)
        root_at = base + root_sector * SECTOR
        if root_size == 0 or root_size > 32 * 1024 * 1024:
            continue
        if root_at > image_size or root_size > image_size - root_at:
            continue
        return base, root_sector, root_size
    return None


def find_entry(f, base, sector, size, wanted):
    """Walk one XDVDFS directory B-tree and find a named entry."""
    if size == 0 or size > 32 * 1024 * 1024:
        raise RuntimeError("invalid XDVDFS directory size")
    f.seek(base + sector * SECTOR)
    table = f.read(size)
    if len(table) != size:
        raise RuntimeError("XDVDFS directory is truncated")

    seen = set()
    stack = [0]
    while stack:
        index = stack.pop()
        # B-tree pointers are four-byte units. 0xFFFF is the no-child marker;
        # entries with two 0xFFFF children are valid leaves, not padding.
        if len(table) < 14 or index > (len(table) - 14) // 4:
            raise RuntimeError("XDVDFS directory contains an out-of-range B-tree pointer")
        if index in seen:
            raise RuntimeError("XDVDFS directory contains a cyclic or duplicate B-tree entry")
        seen.add(index)
        offset = index * 4
        left, right, start, length, attributes, name_length = struct.unpack_from(
            "<HHIIBB", table, offset
        )
        if offset + 14 + name_length > len(table):
            raise RuntimeError("XDVDFS directory entry name exceeds its directory")
        raw_name = table[offset + 14: offset + 14 + name_length]
        name = raw_name.decode("latin-1")
        if not name or name in (".", "..") or "/" in name or "\\" in name or "\0" in name:
            raise RuntimeError("XDVDFS directory contains an invalid entry name")
        if name.lower() == wanted.lower():
            return start, length, attributes
        if left != 0xFFFF:
            stack.append(left)
        if right != 0xFFFF:
            stack.append(right)
    return None


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    image, path, out = sys.argv[1], sys.argv[2], sys.argv[3]
    with open(image, "rb") as f:
        found = find_partition(f)
        if not found:
            sys.exit("not an Xbox / Xbox 360 disc image (no XDVDFS volume found)")
        base, sector, size = found
        print(f"game partition at {base:#x}, root directory at sector {sector}")
        parts = [p for p in path.replace("\\", "/").split("/") if p]
        for i, part in enumerate(parts):
            entry = find_entry(f, base, sector, size, part)
            if not entry:
                sys.exit(f"{part} is not on the disc")
            sector, size, attributes = entry
            is_directory = bool(attributes & 0x10)
            if i < len(parts) - 1 and not is_directory:
                sys.exit(f"{part} is not a folder")
            if i == len(parts) - 1 and is_directory:
                sys.exit(f"{part} is a folder, not a file")
        if size == 0:
            sys.exit(f"{path} is empty")
        file_start = base + sector * SECTOR
        image_size = __import__("os").fstat(f.fileno()).st_size
        if file_start > image_size or size > image_size - file_start:
            sys.exit(f"{path} extends beyond the disc image")
        f.seek(file_start)
        remaining = size
        with open(out, "wb") as o:
            while remaining:
                chunk = f.read(min(remaining, 1 << 20))
                if not chunk:
                    sys.exit("the image ends before the file does")
                o.write(chunk)
                remaining -= len(chunk)
    print(f"{path}: {size} bytes -> {out}")


if __name__ == "__main__":
    main()
