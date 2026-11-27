#!/usr/bin/env python3
"""Copies one file out of an Xbox / Xbox 360 disc image (XDVDFS), without
extracting the rest -- for the build, which only needs default.xex.

    python3 -I tools/ios/xiso_extract.py <image.iso> default.xex <out file>

An Xbox 360 image keeps its game partition at a fixed offset that depends on
the disc format (XGD2, XGD3, or none for an already-trimmed XISO); each is
tried. Inside, the volume descriptor ("MICROSOFT*XBOX*MEDIA") at sector 32
names the root directory, and a directory is a binary tree of entries:

    u16 left, u16 right   (child offsets in 4-byte units; 0 = none)
    u32 sector, u32 size  (the entry's data)
    u8 attributes, u8 name length, name
"""
import struct
import sys

SECTOR = 2048
MAGIC = b"MICROSOFT*XBOX*MEDIA"
PARTITIONS = [0, 0xFD90000, 0x2080000, 0x18300000]   # XISO, XGD2, XGD3, XGD1


def find_partition(f):
    for base in PARTITIONS:
        f.seek(base + 32 * SECTOR)
        head = f.read(28)
        if head[:20] == MAGIC:
            root_sector, root_size = struct.unpack_from("<II", head, 20)
            return base, root_sector, root_size
    return None


def find_entry(f, base, sector, size, wanted):
    """Walks one directory's tree for `wanted` (case-insensitive)."""
    f.seek(base + sector * SECTOR)
    table = f.read(size)
    seen = set()
    stack = [0]
    while stack:
        offset = stack.pop()
        if offset in seen or offset + 14 > len(table):
            continue
        seen.add(offset)
        left, right, start, length, attributes, name_length = struct.unpack_from("<HHIIBB", table, offset)
        if left == 0xFFFF and right == 0xFFFF:
            continue                                      # padding
        name = table[offset + 14: offset + 14 + name_length].decode("latin-1")
        if name.lower() == wanted.lower():
            return start, length, attributes
        if left:
            stack.append(left * 4)
        if right:
            stack.append(right * 4)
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
        f.seek(base + sector * SECTOR)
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
