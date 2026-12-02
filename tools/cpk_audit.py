#!/usr/bin/env python3
"""Check the outer CriPak container signature and bounds for CPK files in an XDVDFS image.

This is deliberately a structural preflight, not a full CPK/TOC decompressor or
proof that every archive is required by the selected PES region.
"""
import pathlib
import sys

SECTOR = 2048

def main():
    iso_path = pathlib.Path(sys.argv[1])
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
    from xdvdfs import XDvdFs

    fs = XDvdFs(str(iso_path))
    rows = []
    try:
        for name, sector, size, attr, isdir in fs.walk():
            if isdir or not name.lower().endswith(".cpk"):
                continue
            offset = fs.base + sector * SECTOR
            # Subtraction-based bounds checks avoid overflow-prone end offsets
            # and keep malformed sector metadata from seeking outside the image.
            if (size < 16 or offset > fs.image_size or
                    size > fs.image_size - offset):
                status, signature = "INVALID_BOUNDS_OR_SIZE", ""
            else:
                fs.f.seek(offset)
                header = fs.f.read(4)
                signature = header.decode("ascii", errors="replace")
                status = ("CPK_SIGNATURE_OK"
                          if len(header) == 4 and signature == "CPK "
                          else "BAD_SIGNATURE")
            rows.append((name, size, signature, status))
    finally:
        fs.f.close()

    print("CPK OUTER-HEADER PREFLIGHT")
    print("==========================")
    for name, size, signature, status in sorted(rows):
        print(f"{status}\t{size}\t{signature!r}\t{name}")
    bad = [r for r in rows if r[3] != "CPK_SIGNATURE_OK"]
    print(f"SUMMARY: {len(rows)} CPK files; {len(rows)-len(bad)} signature OK; {len(bad)} failed")
    if not rows or bad:
        return 2
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
