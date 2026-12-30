"""Writes script packages (Core.u, Engine.u, ...) with just the declarations that some assets need.

    python tests/scripts.py <output> <packages>...

For tests without the real script packages. The types of arrays are worked out from the assets, so this can't show whether
the generator reads real declarations. It writes UDK's layout, or the game's
with licensee version 34 if the output's name ends in "game"."""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from unreal import PACKED, REFERENCES, Broken, Package, Prop, Ref

pack = struct.pack
FIELDS = {"Vector": "XYZ", "LinearColor": "RGBA", "Color": "BGRA", "Vector2D": "XY", "Vector4": "XYZW", "Quat": "XYZW", "Guid": "ABCD", "IntPoint": "XY"}
# What the tool asks about: which class is based on which
BASES = {"Texture2D": "Texture", "TextureCube": "Texture", "TextureRenderTarget": "Texture", "TextureRenderTarget2D": "TextureRenderTarget",
         "TextureRenderTargetCube": "TextureRenderTarget", "Texture": "Surface",
         "ScriptedTexture": "TextureRenderTarget2D", "TeamColorScriptedTexture_TA": "ScriptedTexture",
         "Material": "MaterialInterface", "DecalMaterial": "Material", "MaterialInstance": "MaterialInterface", "MaterialInstanceConstant": "MaterialInstance",
         "MaterialInterface": "Surface", "MaterialExpressionStaticSwitchParameter": "MaterialExpressionStaticBoolParameter", "MaterialExpressionStaticBoolParameter": "MaterialExpressionParameter",
         "MaterialExpressionScalarParameter": "MaterialExpressionParameter", "MaterialExpressionVectorParameter": "MaterialExpressionParameter", "MaterialExpressionParameter": "MaterialExpression",
         "MaterialExpressionTextureSampleParameter": "MaterialExpressionTextureSample", "MaterialExpressionTextureSampleParameter2D": "MaterialExpressionTextureSampleParameter",
         "MaterialExpressionTextureSampleParameterCube": "MaterialExpressionTextureSampleParameter", "MaterialExpressionTextureSample": "MaterialExpression",
         "ParticleSpriteEmitter": "ParticleEmitter", "StaticMeshComponent": "MeshComponent", "MeshComponent": "Component"}


def kind_of(values):
    """The type of an array's elements, from the values that arrays of that name have."""
    seen = [v for v in values if v]
    if not seen: return None
    items = [i for v in seen if isinstance(v, list) for i in v if i is not None]
    if any(isinstance(i, Ref) for i in items): return "ObjectProperty"
    if any(isinstance(v, tuple) for v in seen):
        raw = [v for v in seen if isinstance(v, tuple)]
        if any(len(d) == 4 * n for _, n, d in raw): return "FloatProperty" if any(b"\0\0\0" not in d for _, n, d in raw) else "IntProperty"
        size = len(raw[0][2]) // raw[0][1]
        return {1: "ByteProperty", 16: ("StructProperty", "Vector4"), 12: ("StructProperty", "Vector")}.get(size)
    if any(isinstance(i, list) for i in items): return ("StructProperty", None)
    return "NameProperty" if all(isinstance(i, str) for i in items) else None


# Only exist in C++, so the game's script packages don't have them, either
NATIVE = {"StaticMesh", "FracturedStaticMesh", "Level", "World", "Model", "Polys", "NavigationMeshBase", "LightMapTexture2D", "ShadowMapTexture2D", "ShadowMap1D", "ShadowMap2D"}


class World:
    def __init__(self):
        self.arrays = {}                                # {owner: {name: [values]}}
        self.classes = {}                               # {name: package}
        self.components = set()

    def look(self, owner, props):
        mine = self.arrays.setdefault(owner, {})
        for p in props:
            if p.type == "ArrayProperty":
                mine.setdefault(p.name, []).append(p.value)
                if isinstance(p.value, list):
                    for i in p.value:
                        if isinstance(i, list): self.look(f"{owner}_{p.name}_Item", i)
            elif p.type == "StructProperty" and isinstance(p.value, list): self.look(p.tag, p.value)

    def add(self, package):
        for i in package.imports:
            if i.cls == "Class" and i.outer and i.name not in NATIVE: self.classes[i.name] = package.object(i.outer).name.lower()
        for o in package.exports:
            if not o.class_index or not o.size: continue
            try: props, _ = package.read(o)
            except Broken as e: print("skipped", e); continue
            if o.before: self.components.add(o.cls)
            self.look(o.cls, props)


class Script:
    """One package. Every class, struct and variable is an export."""
    def __init__(self, title, licensee): self.title, self.licensee, self.names, self.imports, self.exports = title, licensee, {}, {}, []
    def name(self, text): return pack("<2i", self.names.setdefault(text, len(self.names)), 0)

    def import_(self, cls, outer, name):
        key = (cls, outer, name)
        if key not in self.imports: self.name("Core"), self.name(cls), self.name(name); self.imports[key] = -len(self.imports) - 1
        return self.imports[key]

    def outside(self, package, cls, name): return self.import_(cls, self.import_("Package", 0, package), name)
    def reserve(self, cls, outer, name): self.name(name); self.exports.append([cls, outer, name, b""]); return len(self.exports)

    def fill_variable(self, ref, following, kind, target=0, size=1):
        name = self.exports[ref - 1][2]; body = pack("<i", -1) + self.name("None") + pack("<iHHQ", following, size, 0, 0) + self.name("None") + pack("<i", 0)
        if self.licensee >= 11: body += pack("<i", len(name) + 1) + name.encode() + b"\0"
        if kind in ("ByteProperty", "StructProperty", "ArrayProperty"): body += pack("<i", target)
        if kind == "ObjectProperty": body += pack("<i", target) + (self.name("None") if self.licensee >= 32 else b"")
        if kind == "BoolProperty" and self.licensee > 32: body += pack("<i", 0)
        self.exports[ref - 1][3] = body

    def struct(self, ref, base, variables, flags, is_class, find):
        refs = [self.reserve(k if isinstance(k, str) else k[0], ref, n) for n, k, _ in variables]
        for i, (r, (name, kind, size)) in enumerate(zip(refs, variables)):
            following = refs[i + 1] if i + 1 < len(refs) else 0
            if isinstance(kind, tuple) and kind[0] == "ArrayProperty":
                inner = kind[1]; ik = inner if isinstance(inner, str) else inner[0]
                child = self.reserve(ik, r, name); self.fill_variable(child, 0, ik, 0 if isinstance(inner, str) else find(inner[1]))
                self.fill_variable(r, following, "ArrayProperty", child)
            elif isinstance(kind, tuple): self.fill_variable(r, following, kind[0], find(kind[1]), size)
            else: self.fill_variable(r, following, kind, 0, size)
        code = b"\x53" * 7                              # stands for the code, which has to be skipped
        body = pack("<i", -1) + (b"" if is_class else self.name("None")) + pack("<i", 0) + pack("<iiii", base, 0, refs[0] if refs else 0, 0) + pack("<4i", 1, 2, 9, len(code)) + code
        if not is_class: body += pack("<I", flags) + self.name("None")
        else:
            game = self.licensee
            body += pack("<IHI", 0, 0xFFFF, 0) + pack("<i", 1) + self.name("None") + pack("<i", 0) + pack("<I", 0) + (pack("<I", 0) if game else b"") + pack("<i", 0) + self.name("None")
            body += pack("<ii", 0, 0) + pack("<4i", 0, 0, 0, 0) + pack("<i", 0) + pack("<i", 1) + self.name("Object") + pack("<i", 0)
            if game: body += pack("<i", 2) + b"x\0" + pack("<ii", 0, 0)
            body += self.name("None") + pack("<i", 0) + (pack("<i", 0) if game else b"")
        self.exports[ref - 1][3] = body

    def to_bytes(self):
        kinds = {}
        for e in self.exports:
            if e[0] != "Class" and e[0] not in kinds: kinds[e[0]] = self.outside("Core", "Class", e[0])
        names = b"".join(pack("<i", len(n) + 1) + n.encode("latin-1") + b"\0" + bytes(8) for n in self.names)
        imports = b"".join(self.name("Core") + self.name(c) + pack("<i", o) + self.name(n) for c, o, n in self.imports)
        head = lambda *a: pack("<IHHi", 0x9E2A83C1, 868, self.licensee, a[4]) + pack("<i", 5) + b"None\0" + pack("<I", 1) + pack("<11i", len(self.names), a[0], len(self.exports), a[2], len(self.imports), a[1], a[3], a[4], 0, 0, 0) + bytes(16) + pack("<i", 0) + pack("<4i", 12791, 0, 0, 0) + bytes(12)
        entry = 72 if self.licensee >= 22 else 68; a0 = len(head(0, 0, 0, 0, 0)); a1 = a0 + len(names); a2 = a1 + len(imports); a3 = a2 + entry * len(self.exports); at = a3
        table = b""
        for cls, outer, name, body in self.exports:
            table += pack("<3i", kinds.get(cls, 0), 0, outer) + self.name(name) + pack("<iQ", 0, 0x0007000400000000) + pack("<iq" if self.licensee >= 22 else "<ii", len(body), at) + bytes(28); at += len(body)
        return head(a0, a1, a2, a3, a3) + names + imports + table + b"".join(e[3] for e in self.exports)


def main(output, *paths):
    world = World(); output = Path(output); output.mkdir(parents=True, exist_ok=True); licensee = 34 if output.name.endswith("game") else 0
    for p in paths: world.add(Package(Path(p).read_bytes()))
    for c in world.classes: BASES.setdefault(c, "Component" if c in world.components and c != "Component" else "MaterialExpression" if c.startswith("MaterialExpression") and c != "MaterialExpression" else "Object")
    for c in list(BASES): BASES.setdefault(BASES[c], "Object"); world.classes.setdefault(c, "engine"); world.classes.setdefault(BASES[c], "engine")
    del BASES["Object"]; world.classes["Object"] = "core"; world.classes["Component"] = "core"; titles = {"core": "Core", "engine": "Engine", "projectx": "ProjectX", "tagame": "TAGame", "akaudio": "AkAudio"}

    variables = lambda owner: [(n, ("ArrayProperty", (k[0], k[1] or f"{owner}_{n}_Item") if isinstance(k, tuple) else k), 1) for n, v in world.arrays.get(owner, {}).items() if (k := kind_of(v))]
    structs = {s: [(f, {"f": "FloatProperty", "i": "IntProperty", "I": "IntProperty", "B": "ByteProperty"}[PACKED[s][-1]], 1) for f in fields] for s, fields in FIELDS.items()}
    structs |= {"Rotator": [(f, "IntProperty", 1) for f in ("Pitch", "Yaw", "Roll")], "Plane": [("W", "FloatProperty", 1)], "Matrix": [(f, ("StructProperty", "Plane"), 1) for f in ("XPlane", "YPlane", "ZPlane", "WPlane")],
                "Box": [("Min", ("StructProperty", "Vector"), 1), ("Max", ("StructProperty", "Vector"), 1), ("IsValid", "ByteProperty", 1)]}
    packed = set(structs); structs |= {s: variables(s) for s in world.arrays if s not in world.classes and s not in NATIVE}

    files = {p: Script(titles.get(p, p), licensee) for p in {*world.classes.values(), "core"}}; core = files["core"]
    refs = {s: core.reserve("ScriptStruct", 0, s) for s in structs}
    for s, v in structs.items(): core.struct(refs[s], refs["Vector"] if s == "Plane" else 0, v, 0x20 if s in packed else 0, False, refs.get)
    where = {c: files[p].reserve("Class", 0, c) for c, p in world.classes.items()}
    for c, p in world.classes.items():
        f = files[p]; base = BASES.get(c)
        parent = 0 if not base else where[base] if world.classes[base] == p else f.outside(titles[world.classes[base]], "Class", base)
        f.struct(where[c], parent, variables(c), 0, True, lambda s, f=f: refs[s] if f is core else f.outside("Core", "ScriptStruct", s))
    for f in files.values(): (output / f"{f.title}.u").write_bytes(f.to_bytes())
    print(f"{len(world.classes)} classes and {len(structs)} structs in {len(files)} packages")


if __name__ == "__main__": main(*sys.argv[1:])
