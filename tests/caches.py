"""Writes .tfc files with stand-in pictures at the places where a package of the game expects its larger textures.

    python tests/caches.py <package> <output folder>

For tests without the game. It can't show whether the game's own files are read correctly."""
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from unreal import Package

BLOCK = 0x20000


def stored(size, k):
    """`size` bytes in the engine's compressed format."""
    data = bytes([k % 251]) * size; blocks = [(zlib.compress(data[i:i + BLOCK]), len(data[i:i + BLOCK])) for i in range(0, size, BLOCK)]
    return struct.pack("<I3i", 0x9E2A83C1, BLOCK, sum(len(c) for c, _ in blocks), size) + b"".join(struct.pack("<2i", len(c), n) for c, n in blocks) + b"".join(c for c, _ in blocks)


def main(package, folder):
    p = Package(Path(package).read_bytes()); files = {}; count = 0
    for o in p.exports:
        if o.cls != "Texture2D": continue
        props, r = p.read(o); cache = next((q.value for q in props if q.name == "TextureFileCacheName"), "None")
        def bulk():
            flags, size, kept = r.unpack("I2i"); offset = r.unpack("q") if flags & 1 else r.skip(kept)
            return flags, size, kept, offset
        bulk()
        for _ in range(r.i32()):
            flags, size, kept, offset = bulk(); r.skip(8)
            if not flags & 1 or size <= 0: continue
            data = stored(size, count); count += 1
            if len(data) > kept: raise SystemExit(f"{o.path}: {len(data)} bytes don't fit into {kept}")
            if cache not in files: files[cache] = open(Path(folder) / f"{cache}.tfc", "wb")
            files[cache].seek(offset); files[cache].write(data.ljust(kept, b"\0"))
    print(f"{count} pictures in {', '.join(files)}")


if __name__ == "__main__":
    Path(sys.argv[2]).mkdir(parents=True, exist_ok=True); main(*sys.argv[1:])
