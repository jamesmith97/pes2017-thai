#!/usr/bin/env python3
"""Minimal XDVDFS (Xbox/Xbox360 disc) reader: list + extract."""
import struct, sys, os

SECTOR = 2048
MAGIC = b"MICROSOFT*XBOX*MEDIA"

class XDvdFs:
    def __init__(self, path):
        self.f = open(path, "rb")
        self.image_size = os.fstat(self.f.fileno()).st_size
        self.base = self._find_base()
        if self.base + 32 * SECTOR + SECTOR > self.image_size:
            raise RuntimeError("Volume descriptor sector beyond image bounds")
        self.f.seek(self.base + 32 * SECTOR)
        vd = self.f.read(SECTOR)
        assert vd[:20] == MAGIC and vd[0x7EC:0x800] == MAGIC, "bad volume descriptor"
        self.root_sector, self.root_size = struct.unpack_from("<II", vd, 0x14)
        root_start = self.base + self.root_sector * SECTOR
        empty_root = self.root_sector == 0 and self.root_size == 0
        # XDVDFS uses (sector, size) = (0, 0) for an empty root table.
        if ((self.root_sector == 0) != (self.root_size == 0) or
                self.root_size > 32 * 1024 * 1024 or
                (not empty_root and
                 (root_start > self.image_size or self.root_size > self.image_size - root_start))):
            raise RuntimeError("Root directory sector range exceeds supported image bounds")
        self.visited_dirs = set()

    def _find_base(self):
        for off in (0x0, 0xFD90000, 0x2080000, 0x18300000, 0x18310000):
            if off + 32 * SECTOR + 20 <= self.image_size:
                self.f.seek(off + 32 * SECTOR)
                if self.f.read(20) == MAGIC:
                    return off
        raise RuntimeError("XDVDFS magic not found at known offsets")

    def _read(self, sector, size):
        start = self.base + sector * SECTOR
        if start > self.image_size or size < 0 or size > self.image_size - start:
            raise ValueError(f"Requested sector range [{start}, {start + size}) exceeds image size {self.image_size}")
        self.f.seek(start)
        return self.f.read(size)

    def _walk_dir(self, sector, size, prefix="", depth=0):
        if size == 0:
            return
        if depth > 32 or size > 32 * 1024 * 1024:
            raise RuntimeError("Invalid nested XDVDFS directory metadata")
        if sector in self.visited_dirs:
            raise RuntimeError("XDVDFS directory cycle or duplicate directory sector")
        self.visited_dirs.add(sector)

        data = self._read(sector, size)
        # XDVDFS may store an allocated empty directory as an all-0xFF
        # first entry. Treat it as empty instead of parsing filler as a name.
        if len(data) >= 14 and data[:14] == bytes([0xFF]) * 14:
            return
        stack = [0]
        seen = set()
        while stack:
            off = stack.pop()
            # Entry offsets are stored in four-byte units. Reject bad pointers
            # rather than silently skipping metadata and auditing a partial tree.
            if len(data) < 14 or off > (len(data) - 14) // 4:
                raise RuntimeError("XDVDFS directory contains an out-of-range B-tree pointer")
            if off in seen:
                raise RuntimeError(
                    "XDVDFS directory contains a cyclic or duplicate B-tree entry "
                    f"(directory sector={sector}, entry index={off}, byte offset={off * 4}, "
                    f"directory={prefix!r})"
                )
            seen.add(off)
            p = off * 4
            left, right, start, fsize, attr, nlen = struct.unpack_from("<HHIIBB", data, p)
            if p + 14 + nlen > len(data):
                raise RuntimeError("XDVDFS directory entry name extends beyond its directory")

            raw_name = data[p + 14 : p + 14 + nlen].decode("latin-1", errors="replace")
            if (not raw_name or raw_name in (".", "..") or
                    "/" in raw_name or "\\" in raw_name or "\0" in raw_name):
                raise RuntimeError("XDVDFS directory contains an invalid file name")
            name = raw_name
            full = prefix + name
            if len(full) > 4096:
                raise RuntimeError("XDVDFS path exceeds the supported maximum length")

            # Retail XDVDFS images use both 0 and 0xFFFF for an absent
            # child pointer. Offset zero is the root entry itself, so following
            # a zero child would incorrectly recurse back to the root.
            if left not in (0, 0xFFFF):
                stack.append(left)
            if right not in (0, 0xFFFF):
                stack.append(right)

            if attr & 0x10:
                yield (full + "/", start, fsize, attr, True)
                yield from self._walk_dir(start, fsize, full + "/", depth + 1)
            else:
                file_start = self.base + start * SECTOR
                if file_start > self.image_size or fsize > self.image_size - file_start:
                    raise RuntimeError(f"XDVDFS file extends beyond image: {full}")
                yield (full, start, fsize, attr, False)

    def walk(self):
        self.visited_dirs.clear()
        yield from self._walk_dir(self.root_sector, self.root_size)

    def extract(self, sector, size, dest):
        os.makedirs(os.path.dirname(dest) or ".", exist_ok=True)
        start = self.base + sector * SECTOR
        if start > self.image_size or size < 0 or size > self.image_size - start:
            raise ValueError(f"File extraction range [{start}, {start + size}) exceeds image size {self.image_size}")
        self.f.seek(start)
        with open(dest, "wb") as o:
            left = size
            while left:
                chunk = self.f.read(min(1 << 22, left))
                if not chunk:
                    raise IOError(f"Truncated ISO read: expected {size} bytes, got {size - left}")
                o.write(chunk)
                left -= len(chunk)

if __name__ == "__main__":
    iso = sys.argv[1]
    fs = XDvdFs(iso)
    print(f"# partition base = 0x{fs.base:X}, root sector {fs.root_sector}, size {fs.root_size}", file=sys.stderr)
    entries = sorted(fs.walk())
    if len(sys.argv) == 2:
        total = 0
        for name, sec, size, attr, isdir in entries:
            print(f"{'D' if isdir else 'F'} {size:12d} {sec:9d}  {name}")
            if not isdir:
                total += size
        print(f"# {len(entries)} entries, {total/1e9:.2f} GB of files", file=sys.stderr)
    else:
        outdir = sys.argv[2]
        outdir_canon = os.path.realpath(outdir)
        want = [w.lower() for w in sys.argv[3:]]
        for name, sec, size, attr, isdir in entries:
            if isdir or name.startswith("$SystemUpdate"):
                continue
            if want and not any(w in name.lower() for w in want):
                continue
            dest = os.path.realpath(os.path.join(outdir, name))
            if not dest.startswith(outdir_canon + os.sep) and dest != outdir_canon:
                print(f"Skipping unsafe path: {name}", file=sys.stderr)
                continue
            if os.path.exists(dest) and os.path.getsize(dest) == size:
                print(f"already exists: {name}")
                continue
            fs.extract(sec, size, dest)
            print(f"extracted {name} -> {dest} ({size} bytes)")
