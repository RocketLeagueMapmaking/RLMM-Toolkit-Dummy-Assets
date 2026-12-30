"""Rewrites a package in UDK's layout the way Rocket League stores it: cooked, licensee version 34, 64-bit offsets, and no
offsets in front of bulk data.

    python tests/as_game.py <package> <output>

A stand-in for the game's own packages. It can't show whether the layout is right."""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from unreal import Package, Reader

TEXTURES = ("Texture2D", "LightMapTexture2D", "TextureCube", "TextureRenderTarget2D", "TextureRenderTargetCube", "TeamColorScriptedTexture_TA")


def offsets(p, o):
    """Where an object has the offsets of its bulk data."""
    if o.cls not in (*TEXTURES, "StaticMesh"): return []
    _, r = p.read(o); out = []

    def bulk():
        r.skip(8); size = r.i32(); out.append(r.pos); assert r.i32() == r.pos; r.skip(size)
    if o.cls == "StaticMesh":
        r.skip(28 + 4 + 24)
        for _ in range(2): size = r.i32(); r.skip(size * r.i32())
        r.skip(24); bulk(); return out
    bulk()
    if "Texture2D" in o.cls:
        for _ in range(r.i32()): bulk(); r.skip(8)      # what follows is for mobile devices, and isn't read
    return out


def main(source, target):
    p = Package(Path(source).read_bytes()); data = p.data; bodies = []
    for o in p.exports:
        if o.name == "EditorColorVector" or o.name.startswith("WizardNode"): bodies.append(b""); continue         # added by another tool
        at, body = o.offset, b""
        for x in offsets(p, o): body += data[at:x]; at = x + 4
        bodies.append(body + data[at:o.offset + o.size])
    r = Reader(data, p.exports_at, len(data)); table = b""; entries = []
    for _ in bodies: first = data[r.pos:r.pos + 32]; r.skip(40); at = r.pos; r.skip(4); r.skip(4 * r.i32() + 20); entries.append((first, data[at:r.pos]))
    out = bytearray(data[:min(o.offset for o in p.exports)]); start = len(out) + sum(12 + len(a) + len(b) for a, b in entries)
    for (first, last), body in zip(entries, bodies): table += first + struct.pack("<iq", len(body), start) + last; start += len(body)
    struct.pack_into("<H", out, 6, 34); struct.pack_into("<I", out, p.flags_at, p.flags | 8); struct.pack_into("<i", out, p.counts_at + 12, len(out))
    Path(target).write_bytes(bytes(out) + table + b"".join(bodies))


if __name__ == "__main__": main(*sys.argv[1:])
