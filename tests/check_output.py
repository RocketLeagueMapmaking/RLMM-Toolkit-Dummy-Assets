"""Compares a generated package with the one it was made from, using another reader.

    python tests/check_output.py <original> <result> [longest side of a texture] [vertices: a number, "box" or "all"]"""
import math
import struct
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from unreal import Broken, Package, Reader, Ref

BLOCKS = {"PF_DXT1": 8, "PF_DXT3": 16, "PF_DXT5": 16, "PF_BC5": 16}
PIXELS = {"PF_A8R8G8B8": 4, "PF_G8": 1, "PF_V8U8": 2}
REWRITTEN = {"Material", "DecalMaterial"}               # their nodes are checked on their own
MESH = {"BodySetup", "UseSimpleBoxCollision", "UseSimpleLineCollision", "UseSimpleRigidBodyCollision", "UseSimpleKarmaCollision", "LightMapCoordinateIndex", "LODInfo"}
TEXTURE = {"SizeX", "SizeY", "Format", "MipTailBaseIdx", "TextureFileCacheName", "FirstResourceMemMip", "DeferCompression", "bIsSourceArtUncompressed"}
ALWAYS = {"SourceFilePath", "SourceFileTimestamp", "ThumbnailImage", "bHasStaticPermutationResource", "bHasQualitySwitch", "bHasHandheldQualityConnection"}
problems = []


def wrong(o, what): problems.append(f"{o.cls} {o.path}: {what}")


def sections(r, offset):
    """(bounds, box, nodes, triangles of the collision tree, raw triangles, [(material, first, count, low, high, collision)]) of a StaticMesh"""
    bounds = r.unpack("7f"); r.i32(); box = r.unpack("6f")
    size, n = r.unpack("2i"); nodes = [r.unpack("6B") for _ in range(n)]; size, n = r.unpack("2i"); tree = [r.unpack("4H") for _ in range(n)]
    r.skip(24); r.skip(4); count, size = r.unpack("2i")
    if offset and r.i32() != r.pos: raise Broken("bulk data at the wrong place")
    start = r.pos; r.skip(size); out = []
    for _ in range(r.i32()):
        s = r.unpack("9i"); r.skip(8 * r.i32() + 1); out.append((s[0], *s[4:8], s[1]))
    return bounds, box, nodes, tree, (start, count, size), out


def same(a, b, exists):
    """Whether two values are the same, if what isn't in the result counts as none."""
    if isinstance(a, list) and a and all(x is None or isinstance(x, Ref) for x in a) and isinstance(b, tuple) and b[0] == "raw":
        return b[1] == len(a) and not any(b[2]) and not any(x and exists(x) for x in a)      # a list with only None
    if isinstance(a, Ref): return b == a if exists(a) else b is None
    if isinstance(a, list) and isinstance(b, list):
        if a and isinstance(a[0], tuple) and hasattr(a[0], "tag"): return not compare(a, b, exists)
        return len(a) == len(b) and all(same(x, y, exists) for x, y in zip(a, b))
    return a == b or a != a or (a in (None, 0.0) and b in (None, 0.0))


def compare(a, b, exists, ignored=()):
    out = []; there = {(p.name, p.index): p for p in b}
    for p in a:
        if p.name in ignored or p.type == "DelegateProperty": continue
        if p.tag == "ExpressionInput" and not any(q.name == "Expression" and q.value and exists(q.value) for q in p.value): continue
        q = there.get((p.name, p.index))
        if not q and p.name == "Texture" and not (p.value and exists(p.value)): continue        # then the default is better than none
        if not q: out.append(f"{p.name} is missing")
        elif (p.type, p.tag) != (q.type, q.tag) or not same(p.value, q.value, exists): out.append(f"{p.name} was {str(p.value)[:80]}, is {str(q.value)[:80]}")
    names = {(p.name, p.index) for p in a}
    return out + [f"{n} is new" for n, i in there if (n, i) not in names and n not in ignored]


def geometry(r):
    """(positions, tangents, normals and UVs, colors, triangles) after the sections"""
    if r.unpack("4i")[0] != 12: raise Broken("no positions")
    r.pos -= 4; at = [r.unpack("3f") for _ in range(r.i32())]
    uvs, stride, _, full, _, count = r.unpack("6i"); frames = [r.unpack(f"8B{uvs * 2}{'f' if full else 'e'}") for _ in range(count)]
    _, count = r.unpack("2i"); colors = []
    if count: r.skip(8); colors = [r.unpack("I") for _ in range(count)]
    if r.i32() != len(at): raise Broken("another number of vertices")
    size, m = r.unpack("2i"); flat = r.unpack(f"{m}{'I' if size == 4 else 'H'}") if m else (); return at, frames, colors, [flat[i:i + 3] for i in range(0, m, 3)]


PLACED = {}


def placed(p):
    """{(path of a mesh, slot): Counter of the materials there where the map has it}"""
    if id(p) not in PLACED:
        PLACED[id(p)] = out = {}
        for o in p.exports:
            if "StaticMeshComponent" not in o.cls and o.cls != "TargetIndicator_TA": continue
            try: values = {q.name: q.value for q in p.read(o)[0]}
            except Broken: continue
            if values.get("StaticMesh") and isinstance(values.get("Materials"), list):
                for k, m in enumerate(values["Materials"]):
                    if m: out.setdefault((values["StaticMesh"].path, k), Counter())[m.cls, m.path] += 1
    return PLACED[id(p)]


def expected(parts, original):
    """What an unlimited result has: an empty section gets a triangle without an area, and leftover colors are gone"""
    at, frames, colors, triangles = original; out = []; spans = []
    for _, first, count, *_ in parts:
        spans.append((3 * len(out), count or 1)); out += triangles[first // 3:first // 3 + count] if count else [(0, 0, 0)]
    return at, frames, colors[:len(at)] if len(colors) >= len(at) else [], out, spans


def check_mesh(old, new, o, n, offset, limit):
    _, r = old.read(o); want = sections(r, offset); original = geometry(r) if limit not in ("box", "0") else None; _, r = new.read(n)
    if original and len(original[0]) > 65535 and limit == "all": limit = "65535"
    bounds, box, nodes, tree, (raw_at, raw_count, raw_size), parts = sections(r, True)
    if any(abs(a - b) > 1e-3 * max(1, abs(a)) for a, b in zip(want[0][:6], bounds)): wrong(n, f"bounds {want[0]} became {bounds}")
    materials = [str(old.ref(s[0])) for s in want[5]]
    for k, (was, s) in enumerate(zip(materials, parts)):
        now = new.ref(s[0]); choice = placed(old).get((o.path, k), Counter())
        if was != "None" and str(now) == was: continue
        if now is None and not any(m in {(x.cls, x.path) for x in new.exports} for m in choice): continue
        if now is None or choice[now.cls, now.path] != max(choice.values(), default=1): wrong(n, f"slot {k} was {was}, is {now}, placed with {dict(choice)}")
    if len(parts) != max(len(materials), 1): wrong(n, "another number of materials")
    at, frames, colors, triangles = geometry(r)
    if limit == "0" and (len(triangles) != len(parts) or tree or any(s[5] for s in parts) or any(abs(a - b) > 1e-3 * max(1, abs(a)) for v in at for a, b in zip(v, bounds))): wrong(n, "isn't invisible")
    if limit.isdigit() and len(at) > int(limit) and 3 * len(parts) <= int(limit): wrong(n, f"{len(at)} vertices are too many")
    if original and (limit == "all" or len(original[0]) <= int(limit)):
        if (at, frames, colors, triangles, [s[1:3] for s in parts]) != expected(want[5], original): wrong(n, "isn't the original")
    elif original and 3 * len(parts) <= int(limit):        # else it is a box
        known = set(original[0])
        if any(v not in known for v in at): wrong(n, "has new vertices")
        if any(not s[2] for s, t in zip(parts, want[5]) if t[2]): wrong(n, "nothing is left of a section")
    for part in range(2): _, m = r.unpack("2i"); r.skip(2 * m)
    r.skip(4 + 24 + 16 + 8 + 16 + 12)
    if r.pos != r.end: wrong(n, f"{r.end - r.pos} bytes left over")
    if raw_size != 372 * raw_count or raw_count != len(triangles): wrong(n, "raw triangles don't fit")
    solid = [t for s in parts if s[5] for t in triangles[s[1] // 3:s[1] // 3 + s[2]]]; corners = [at[i] for t in solid for i in t] or [(0, 0, 0)]
    low, high = [min(v[k] for v in corners) for k in range(3)], [max(v[k] for v in corners) for k in range(3)]
    if any(abs(a - b) > 0.01 + 1e-3 * abs(a) for a, b in zip((*low, *high), box)): wrong(n, "the collision box doesn't fit")
    if sorted(tuple(t[:3]) for t in tree) != sorted(solid): wrong(n, "the collision tree has other triangles")
    owner = {}; end = 0
    for i, (_, first, k, lowest, highest, _) in enumerate(parts):
        used = {v for t in triangles[first // 3:first // 3 + k] for v in t}
        if not k and i < len(want[5]) and not want[5][i][2]: continue
        if first != end or not k or (min(used), max(used)) != (lowest, highest): wrong(n, f"section {i} is wrong")
        if original and limit != "all" and len(original[0]) > int(limit) and any(owner.setdefault(v, i) != i for v in used): wrong(n, "sections share vertices")
        end = first + 3 * k
    if end != 3 * len(triangles): wrong(n, "the sections leave out triangles")
    raw = Reader(new.data, raw_at, raw_at + raw_size)
    for t in triangles:
        a, b, c = (at[i] for i in t); u, v = [b[k] - a[k] for k in range(3)], [c[k] - a[k] for k in range(3)]
        cross = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]]; size = math.hypot(*cross)
        normal = [x / 127.5 - 1 for x in frames[t[0]][4:7]]; middle = [(bounds[k] - a[k]) for k in range(3)]
        if size == 0 and (limit == "0" or t[0] == t[1] == t[2]): raw.skip(372); continue
        if size == 0 and not original: wrong(n, "a triangle without an area"); continue
        if not original and sum(-x / size * y for x, y in zip(cross, normal)) < 0.98: wrong(n, "a triangle faces away from its normal")
        got = raw.unpack("9f"); raw.skip(372 - 36)
        if any(abs(x - y) > 1e-3 for x, y in zip(got, (*a, *b, *c))): wrong(n, "a raw triangle is another one")
    check_tree(n, nodes, tree, at, box)


def skeletal(p, o, offset):
    """(bounds, materials, bones, [(material, bones of the chunk, first index, triangles, chunk)], indices, vertices, colors, ...) of a SkeletalMesh"""
    props, r = p.read(o); colors = any(q.name == "bHasVertexColors" and q.value for q in props)
    bounds = r.unpack("7f"); materials = [str(p.ref(r.i32())) for _ in range(r.i32())]; pose = r.unpack("3f3i")
    bones = [(p.name(r), r.unpack("I7f2iI")) for _ in range(r.i32())]; depth = r.i32()
    if r.i32() < 1: raise Broken("no level of detail")
    parts = [r.unpack("2h2iB") for _ in range(r.i32())]; r.skip(4); size = r.unpack("B"); again, n = r.unpack("2i")
    if n and again != size: raise Broken("another index size")
    indices = [r.unpack("H" if size == 2 else "I") for _ in range(n)]; active = [r.unpack("H") for _ in range(r.i32())]; chunks = []
    for _ in range(r.i32()):
        first = r.i32(); rigid = [r.unpack("3f12B8fIB") for _ in range(r.i32())]; soft = [r.unpack("3f12B8fI8B") for _ in range(r.i32())]
        chunks.append((first, rigid, soft, [r.unpack("H") for _ in range(r.i32())], r.unpack("3i")))
    _, count = r.unpack("2i"); required = [r.unpack("B") for _ in range(r.i32())]; flags, elements, size = r.unpack("I2i")
    if offset and r.i32() != r.pos: raise Broken("bulk data at the wrong place")
    points = [r.i32() for _ in range(size // 4)]; uvs = r.i32()
    again, full, _ = r.unpack("3i"); r.skip(24); stride, n = r.unpack("2i")
    if again != uvs or n != count or stride != 28 + uvs * (8 if full else 4) or elements != len(points): raise Broken("another number of vertices")
    vertices = [r.unpack(f"16B3f{uvs * 2}{'f' if full else 'e'}") for _ in range(n)]; tint = []
    if colors: _, m = r.unpack("2i"); tint = [r.unpack("I") for _ in range(m)]
    if r.i32(): raise Broken("more influences")
    r.skip(5); a, b = r.unpack("2i"); r.skip(a * b)
    names = [(p.name(r), r.i32()) for _ in range(r.i32())]
    if r.unpack("3i") != (0, 0, 0): raise Broken("other data")
    clothing = [r.i32() for _ in range(r.i32())]; factors = [r.unpack("f") for _ in range(r.i32())]
    if r.i32() or r.pos != r.end: raise Broken("data left over")
    return dict(bounds=bounds, materials=materials, pose=pose, bones=bones, depth=depth, parts=parts, indices=indices, active=active, chunks=chunks, required=required,
                points=points, vertices=vertices, colors=tint, names=names, clothing=clothing, factors=factors)


def check_skeletal(old, new, o, n, offset, limit):
    a, b = skeletal(old, o, offset), skeletal(new, n, True)
    for key in ("materials", "pose", "bones", "depth", "required", "names", "clothing"):
        if a[key] != b[key]: wrong(n, f"other {key}")
    if [name for name, _ in b["names"]] != [name for name, _ in b["bones"]]: wrong(n, "bones can't be found by name")
    vertices, parts, chunks = b["vertices"], b["parts"], b["chunks"]
    if limit == "0":
        if vertices or parts or b["indices"]: wrong(n, "has faces")
        return
    if len(parts) != max(len(a["parts"]), 1) or [p[0] for p in parts] != [p[0] for p in a["parts"]]: wrong(n, "other sections")
    end = at = 0; low, high = [min(v[16 + k] for v in vertices) for k in range(3)], [max(v[16 + k] for v in vertices) for k in range(3)]
    def corners(mesh, part):                            # what a section draws, without the order of vertices
        bones = mesh["chunks"][part[1]][3]; out = []
        for i in mesh["indices"][part[2]:part[2] + 3 * part[3]]:
            v = mesh["vertices"][i]; out.append((v[:8], tuple((bones[v[8 + k]], v[12 + k]) for k in range(4) if v[12 + k]), v[16:], mesh["colors"][i] if mesh["colors"] else None))
        return out
    known = {c for p in a["parts"] for c in corners(a, p)} if limit not in ("box", "all") else set()
    for i, (part, chunk) in enumerate(zip(parts, chunks)):
        first, rigid, soft, bones, counts = chunk; used = b["indices"][part[2]:part[2] + 3 * part[3]]
        if part[1] != i or part[2] != end or first != at or not part[3]: wrong(n, f"section {i} is wrong")
        if min(used) != first or max(used) != first + len(rigid) + len(soft) - 1: wrong(n, f"section {i} has other vertices than its chunk")
        if counts[:2] != (len(rigid), len(soft)) or len(bones) > 75 or max(bones) >= len(b["bones"]) or set(bones) - set(b["active"]): wrong(n, f"chunk {i} is wrong")
        for k, s in enumerate([*rigid, *soft]):         # the source vertices have to be the drawn ones
            v = vertices[first + k]; inside = (*s[24:25], 0, 0, 0, 255, 0, 0, 0) if k < len(rigid) else s[24:]
            if v[16:19] != s[:3] or v[:3] != s[3:6] or v[4:7] != s[11:14] or [struct.unpack("<e", struct.pack("<e", x))[0] for x in s[15:15 + len(v) - 19]] != list(v[19:]): wrong(n, "a source vertex is another one"); break
            if v[8:9] + v[12:16] != inside[:1] + inside[4:] or sum(v[12:16]) != 255 or (b["colors"] or [s[23]] * len(vertices))[first + k] != s[23]: wrong(n, "a source vertex has other bones or colors"); break
            x, y, z = ([c / 127.5 - 1 for c in s[j:j + 3]] for j in (3, 7, 11)); sign = 1 if v[7] > 127 else -1
            if any(abs(sign * (z[(j + 1) % 3] * x[(j + 2) % 3] - z[(j + 2) % 3] * x[(j + 1) % 3]) - y[j]) > 0.02 for j in range(3)): wrong(n, "a wrong bitangent"); break
            if sum(1 for w in v[12:16] if w) > counts[2]: wrong(n, "too many influences"); break
        end += 3 * part[3]; at += len(rigid) + len(soft)
        if limit == "all" or (limit.isdigit() and len(a["vertices"]) <= int(limit)):
            if corners(a, a["parts"][i]) != corners(b, part): wrong(n, f"section {i} draws something else")
        elif limit != "box" and set(corners(b, part)) - known: wrong(n, "has new vertices")
    if end != len(b["indices"]) or at != len(vertices): wrong(n, "something is not in a section")
    if limit.isdigit() and len(vertices) > int(limit) and 3 * len(parts) <= int(limit): wrong(n, f"{len(vertices)} vertices are too many")
    drawn = [a["vertices"][i][16:19] for i in a["indices"]]
    if limit == "box" and any(abs(x - y) > 0.01 + 1e-3 * abs(x) for x, y in zip((*low, *high), [f(v[k] for v in drawn) for f in (min, max) for k in range(3)])): wrong(n, "the box doesn't fit")
    if limit == "all" and any(abs(x - y) > 1e-3 * abs(x) for x, y in zip(a["factors"], b["factors"])): wrong(n, f"streaming factors {a['factors']} became {b['factors']}")
    if any(vertices[i][16:19] != vertices[j][16:19] for i, j in zip(range(len(vertices)), map({p: k for k, p in enumerate(b["points"])}.get, b["points"]))): wrong(n, "a point has more than one position")


def check_tree(n, nodes, tree, at, box):
    """Each triangle has to be inside of the box of its leaf."""
    def visit(node, start, count, low, high):
        if node >= len(nodes) - 1:
            for t in tree[start:start + count]:
                for v in t[:3]:
                    if any(at[v][k] < low[k] - 0.01 - 1e-4 * abs(low[k]) or at[v][k] > high[k] + 0.01 + 1e-4 * abs(high[k]) for k in range(3)): return wrong(n, "a triangle is outside of its box")
            return
        boxes = [(list(low), list(high)), (list(low), list(high))]
        for k in range(3):
            size = high[k] - low[k]; a, b = nodes[node][k], nodes[node][3 + k]
            boxes[0 if a > 127 else 1][0][k] += (a - 128 if a > 127 else 127 - a) / 127 * size
            boxes[0 if b > 127 else 1][1][k] -= (b - 128 if b > 127 else 127 - b) / 127 * size
        half = (count + 1) // 2; visit(2 * node + 1, start, half, *boxes[0]); visit(2 * node + 2, start + half, count - half, *boxes[1])
    if tree: visit(0, 0, len(tree), box[:3], box[3:])
    elif nodes: wrong(n, "nodes without triangles")


def check_texture(new, n, limit):
    props, r = new.read(n); values = {p.name: p.value for p in props}
    def bulk():
        flags, count, size, at = r.unpack("4i")
        if flags or count != size or at != r.pos: wrong(n, "a wrong bulk data header")
        r.skip(size); return size
    if bulk(): wrong(n, "a source picture")
    mips = [(bulk(), *r.unpack("2i")) for _ in range(r.i32())]; r.skip(28); bulk(); r.skip(4)
    if r.pos != r.end: wrong(n, f"{r.end - r.pos} bytes left over")
    if not limit:
        if mips or values["SizeX"] or values["SizeY"]: wrong(n, "has pixels")
        return
    if not mips or mips[0][1:] != (values["SizeX"], values["SizeY"]) or max(mips[0][1:]) > limit or values["MipTailBaseIdx"] != len(mips) - 1: return wrong(n, f"mips {mips[:1]} don't fit its settings")
    f = values["Format"]
    for size, w, h in mips:
        if size != (((w + 3) // 4) * ((h + 3) // 4) * BLOCKS[f] if f in BLOCKS else w * h * PIXELS[f]): wrong(n, f"a mip of {w} x {h} has {size} bytes")


def check_material(old, new, o, n, nodes):
    values = {p.name: p for p in new.read(n)[0]}; before = {p.name: p for p in old.read(o)[0]}
    listed = [e.path for e in values["Expressions"].value] if "Expressions" in values else []; inside = [e for e in new.exports if e.outer == n.index]
    if sorted(listed) != sorted(e.path for e in inside): wrong(n, "the list of nodes isn't what is inside")
    inputs = {k: next((q.value.path for q in p.value if q.name == "Expression" and q.value), None) for k, p in values.items() if (p.tag or "").endswith("MaterialInput")}
    if None in inputs.values() or set(inputs.values()) - set(listed): wrong(n, f"an input leads nowhere: {inputs}")
    unlit = "LightingModel" in values and values["LightingModel"].value == "MLM_Unlit"
    if ("EmissiveColor" if unlit else "DiffuseColor") not in inputs: wrong(n, "nothing to see")
    parameters = {e.path for e in inside if e.path in nodes}
    if parameters:
        custom = next((e for e in inside if e.name == "DummyParameters"), None)
        reached = {q.value.path for i in {p.name: p for p in new.read(custom)[0]}["Inputs"].value for p in i for q in p.value} if custom else set()
        if reached != parameters or inputs.get("SubsurfaceScatteringRadius") != custom.path: wrong(n, "parameters can't be reached")
    for name in ("BlendMode", "LightingModel", "TwoSided", "PhysMaterial", "bUsedWithStaticLighting"):
        if str(before.get(name)) != str(values.get(name)): wrong(n, f"another {name}")
    r = new.read(n)[1]
    if r.end - r.pos != 84: wrong(n, "the size of its shader data")
    return {k: v.rsplit(".", 1)[-1] for k, v in inputs.items()}


SCRIPTS = {"core", "engine", "gfxui", "akaudio", "projectx", "tagame"}


def importable(p, i, scripts=()):
    """The game has imports inside of exports. UDK can't have them."""
    while i and i.index < 0: i = p.object(i.outer)
    return not i or i.name.lower() in scripts


def check_object(old, new, o, n, exists, limit, vertices):
    """Compares everything about an object but its class and place. The material nodes are checked with their material"""
    offset = not old.licensee; mesh = {"LODInfo"} if vertices == "all" else MESH if vertices in ("box", "0") else MESH - {"LightMapCoordinateIndex"}
    cube = {"SizeX", "SizeY", "NumMips", "bIsCubemapValid", *(f"Face{a}{b}" for a in ("Pos", "Neg") for b in "XYZ")} if not limit else set(); props, r = new.read(n)
    ignored = ALWAYS | (mesh if n.cls == "StaticMesh" else TEXTURE if n.cls == "Texture2D" else {"LODInfo", "bHasVertexColors"} if n.cls == "SkeletalMesh" else cube if n.cls == "TextureCube" else {"RawData"} if n.cls == "SwfMovie" else set()) | ({"MaterialExpressionEditorX", "MaterialExpressionEditorY"} if n.cls.startswith("MaterialExpression") else set())
    for what in compare(old.read(o)[0], props, exists, ignored): wrong(n, what)
    if n.cls == "StaticMesh": check_mesh(old, new, o, n, offset, vertices)
    elif n.cls == "SkeletalMesh": check_skeletal(old, new, o, n, offset, vertices)
    elif n.cls == "Texture2D": check_texture(new, n, limit)
    elif n.cls == "InstancedStaticMeshComponent" and r.unpack("3i") != (0, 80, 0): wrong(n, "its instances")
    elif r.pos != r.end and n.cls not in ("StaticMeshComponent", "StaticMeshComponent_TA", "TargetIndicator_TA", "GlobalLookupTexture_TA", "RB_BodySetup", "TextureCube", "TextureRenderTarget2D", "TextureRenderTargetCube", "TeamColorScriptedTexture_TA", "PhysicsAssetInstance"): wrong(n, "data after its properties")


def main(original, result, limit=128, vertices="box"):
    old, new = (Package(Path(f).read_bytes()) for f in (original, result)); offset = not old.licensee; limit = 1 << 30 if limit == "all" else int(limit)
    if (new.version, new.licensee, new.engine, new.cooker, new.compression, new.chunks) != (868, 0, 12791, 0, 0, 0) or new.flags != 1: problems.append("a wrong header")
    end = new.exports[0].offset
    for e in new.exports:
        if e.offset != end: wrong(e, "a gap in the file")
        end = e.offset + e.size
    if end != len(new.data): problems.append("the file doesn't end after the last object")
    before = {Ref(o.cls, o.path): o for o in old.exports}; after = {Ref(o.cls, o.path): o for o in new.exports}; outside = {Ref(i.cls, i.path) for i in old.imports if importable(old, i, SCRIPTS)}
    outside |= {Ref(i.cls, i.path) for i in old.imports} & {Ref(i.cls, i.path) for i in new.imports}    # in a package from Startup or TAGame
    for i in new.imports:
        if not importable(new, i): problems.append(f"{i.path} is an import inside of an export, which makes UDK crash")
    exists = lambda ref: ref in after or ref in outside; counts = Counter(); previews = Counter()
    for key, n in after.items():
        counts[n.cls] += 1; o = before.get(key)
        try: props, r = new.read(n)
        except Broken as e: wrong(n, e); continue
        if not n.class_index: wrong(n, "has no class")
        if not o:
            if n.name not in ("DummyPreview", "DummyParameters"): wrong(n, "isn't in the original")
            continue
        if n.cls == "Package": continue
        if n.outer and not new.object(n.outer): wrong(n, "outside of everything")
        if n.flags & ARCHETYPE_FLAG != o.flags & ARCHETYPE_FLAG: wrong(n, "is an archetype in only one of them")
        if n.cls in REWRITTEN: previews[str(check_material(old, new, o, n, {k.path for k in before}).get("DiffuseColor"))] += 1; continue
        check_object(old, new, o, n, exists, limit, vertices)
    if new.wrong_sizes: problems.append(f"{new.wrong_sizes} structs with a wrong size")
    unused = set(range(1, len(new.imports) + 1)) - {-i.outer for i in new.imports} - {-e.class_index for e in new.exports} - {-e.archetype for e in new.exports}
    gone = Counter(o.cls for k, o in before.items() if k not in after)
    print(f"{len(new.exports)} objects checked, {len(problems)} problems. Materials show: {dict(previews.most_common(4))}. Not in the result: {dict(gone)}")
    for p in problems[:40]: print("  ", p)
    return bool(problems)


ARCHETYPE_FLAG = 0x400
if __name__ == "__main__": sys.exit(main(*sys.argv[1:]))
