"""A second, separate reader of Unreal packages, so that the tests don't trust the tool's own.

It doesn't need the script packages: where it can't know the type of an array, it guesses."""
import struct
from collections import namedtuple

CLASS_DEFAULT, ARCHETYPE, HAS_STACK = 0x200, 0x400, 0x0200000000000000
PACKED = {"Vector": "3f", "Rotator": "3i", "Color": "4B", "LinearColor": "4f", "Guid": "4I", "Vector2D": "2f", "Vector4": "4f", "Plane": "4f", "Quat": "4f",
          "Matrix": "16f", "Box": "6fB", "IntPoint": "2i"}
NUMBERS = ("RankThresholds", "IncludePaintIDs", "FaceTriData")                          # arrays that look like references
REFERENCES = ("ObjectProperty", "ComponentProperty", "ClassProperty", "InterfaceProperty")
Ref = namedtuple("Ref", "cls path")                     # an object as its class and full path
Prop = namedtuple("Prop", "name index type tag value")


class Broken(Exception): pass


class Reader:
    def __init__(self, data, pos, end): self.data, self.pos, self.end = data, pos, end

    def unpack(self, fmt):
        size = struct.calcsize("<" + fmt)
        if self.pos + size > self.end: raise Broken(f"past the end at {self.pos}")
        out = struct.unpack_from("<" + fmt, self.data, self.pos); self.pos += size
        return out[0] if len(out) == 1 else out

    def i32(self): return self.unpack("i")

    def skip(self, n):
        if n < 0 or self.pos + n > self.end: raise Broken(f"skipping {n} at {self.pos}")
        self.pos += n

    def text(self):
        n = self.i32(); start = self.pos; self.skip(n if n >= 0 else -2 * n)
        return self.data[start:self.pos - 1].decode("latin-1") if n > 0 else self.data[start:self.pos - 2].decode("utf-16-le") if n else ""


class Object:
    def __init__(self, package, index, **values): self.package, self.index = package, index; self.__dict__.update(values)

    @property
    def path(self):
        out, o = self.name, self
        while o.outer: o = self.package.object(o.outer); out = o.name + "." + out
        if self.package.title is None: return out
        return (f"{self.package.title}.{out}" if o.index > 0 and (o.cls != "Package" or not self.package.has_groups) else out).lower()


class Package:
    def __init__(self, data, title=None, has_groups=False):
        """With a title, paths are full ones in lower case. `has_groups`: groups at the top stand for other packages"""
        self.title, self.has_groups = title, has_groups; self.data = data; r = Reader(data, 0, len(data))
        tag, self.version, self.licensee, self.header_size = r.unpack("IHHi")
        if tag != 0x9E2A83C1: raise Broken("no package")
        r.text(); self.flags_at = r.pos; self.flags = r.unpack("I"); self.counts_at = r.pos
        self.wrong_sizes = 0                            # the engine ignores the size of these structs
        names, names_at, exports, exports_at, imports, imports_at = r.unpack("6i")
        self.depends_at, _, _, _, self.thumbnails_at = r.unpack("5i"); self.guid = r.unpack("16s")
        for _ in range(r.i32()): r.skip(12)
        self.engine, self.cooker, self.compression, self.chunks = r.unpack("4i")
        r.pos = names_at; self.names = []
        for _ in range(names): self.names.append(r.text()); r.skip(8)
        r.pos = imports_at; self.imports = []
        for i in range(imports):
            package, cls = self.name(r), self.name(r); outer = r.i32()
            self.imports.append(Object(self, -i - 1, package_of_class=package, cls=cls, outer=outer, name=self.name(r)))
        r.pos = exports_at; self.exports = []; self.exports_at = exports_at
        for i in range(exports):
            cls, base, outer = r.unpack("3i"); name = self.name(r); archetype = r.i32(); flags = r.unpack("Q")
            size, offset = r.unpack("iq" if self.licensee >= 22 else "ii"); r.skip(4); r.skip(4 * r.i32()); r.skip(20)
            if offset + size > len(data): raise Broken(f"{name} lies outside of the file")
            self.exports.append(Object(self, i + 1, class_index=cls, outer=outer, name=name, archetype=archetype, flags=flags, offset=offset, size=size))
        for o in self.exports: o.cls = self.object(o.class_index).name if o.class_index else "Class"

    def object(self, i):
        table = self.exports if i > 0 else self.imports
        if abs(i) > len(table): raise Broken(f"object {i} doesn't exist")
        return table[abs(i) - 1] if i else None

    def name(self, r):
        i, number = r.unpack("2i")
        if not 0 <= i < len(self.names) or number < 0: raise Broken(f"name {i} doesn't exist at {r.pos}")
        return f"{self.names[i]}_{number - 1}" if number else self.names[i]

    def ref(self, i): o = self.object(i); return Ref(o.cls, o.path) if o else None

    # -- properties

    def read(self, o):
        """(properties, a Reader at the data after them). What stands before them isn't known without the class, so it tries."""
        error = None
        for before in (0, 4, 12):
            r = Reader(self.data, o.offset, o.offset + o.size)
            try:
                if o.flags & HAS_STACK: r.skip(22)
                r.skip(before + 4); o.before = before; return self.properties(r), r
            except Broken as e: error = error or e
        raise Broken(f"{o.cls} {o.path}: {error}")

    def properties(self, r):
        out = []
        while (name := self.name(r)) != "None":
            kind = self.name(r); size, index = r.unpack("2i"); tag = None
            if not kind.endswith("Property") or size < 0: raise Broken(f"type {kind} at {r.pos}")
            if kind in ("StructProperty", "ByteProperty"): tag = self.name(r)
            if kind == "BoolProperty": out.append(Prop(name, index, kind, tag, r.unpack("B"))); continue
            start = r.pos
            if tag in PACKED: out.append(Prop(name, index, kind, tag, r.unpack(PACKED[tag]))); self.wrong_sizes += r.pos - start != size; continue
            r.skip(size); inner = Reader(self.data, start, start + size)
            value = [inner.i32() for _ in range(size // 4)] if name in NUMBERS else self.value(inner, kind, tag, size)
            if inner.pos != inner.end: raise Broken(f"{name}: {inner.end - inner.pos} bytes left over")
            out.append(Prop(name, index, kind, tag, value))
        return out

    def value(self, r, kind, tag, size):
        if kind == "IntProperty": return r.i32()
        if kind == "FloatProperty": return r.unpack("f")
        if kind == "StrProperty": return r.text()
        if kind == "NameProperty": return self.name(r)
        if kind in REFERENCES: return self.ref(r.i32())
        if kind == "ByteProperty": return self.name(r) if size == 8 else r.unpack("B")
        if kind == "StructProperty": return r.unpack(PACKED[tag]) if tag in PACKED else self.properties(r)
        if kind == "ArrayProperty": return self.array(r)
        r.pos = r.end; return "?"

    def array(self, r):
        n = r.i32(); start = r.pos; size = r.end - start; self.last_array = (n, size)
        if not n: return []
        for guess in (self.as_structs, self.as_references, self.as_names, self.as_texts):
            r.pos = start
            try:
                out = guess(r, n, size)
                if out is not None and r.pos == r.end: return out
            except (Broken, UnicodeDecodeError): pass
        r.pos = r.end; return ("raw", n, bytes(self.data[start:r.end]))

    def as_structs(self, r, n, size): return [self.properties(r) for _ in range(n)] if size >= 8 * n else None

    def as_references(self, r, n, size):
        if size != 4 * n: return None
        numbers = [r.i32() for _ in range(n)]
        if not any(numbers): return None
        return [self.ref(i) for i in numbers]

    def as_names(self, r, n, size): return [self.name(r) for _ in range(n)] if size == 8 * n else None
    def as_texts(self, r, n, size): return [r.text() for _ in range(n)] if size > 4 * n else None
