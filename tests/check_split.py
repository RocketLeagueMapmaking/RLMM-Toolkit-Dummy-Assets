"""Checks the packages from Startup and TAGame against these two, using another reader.

    python tests/check_split.py <folder with Startup and the Core UPKs> <folder with the results> [longest side of a texture] [vertices]"""
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import check_output as check
from unreal import CLASS_DEFAULT, Broken, Package, Ref

ORDER = ["startup", "akaudio", "core", "engine", "gfxui", "projectx", "tagame"]         # the first one that has an object counts
UDK = ("enginebuildings", "enginedebugmaterials", "enginefonts", "enginematerials", "enginemeshes", "engineproduction", "engineresources", "enginescenes", "enginesounds",
       "enginevolumetrics", "engine_mi_shaders", "engine_materialfunctions", "editor", "nodebuddies", "soundclassesandmodes", "unrealed")


def title_of(path): return path.split(".")[0]


def main(core, results, limit=128, vertices="box"):
    files = {f.stem.removesuffix("_decrypted").lower(): f for f in Path(core).iterdir()}; limit = 1 << 30 if limit == "all" else int(limit); wrong = check.wrong; problems = check.problems
    old = [Package(files[t].read_bytes(), t, True) for t in ORDER if t in files]; new = [Package(f.read_bytes(), f.stem) for f in sorted(Path(results).rglob("*.upk"))]
    titles = {p.title.lower() for p in new}; before = {}; after = {}
    if len(titles) != len(new): problems.append("a package is there twice")
    for p in old:
        for o in p.exports:
            top = o
            while top.outer: top = p.object(top.outer)
            if top.index > 0 and top.cls == "Package" and o.outer: before.setdefault(Ref(o.cls, o.path), o)
    for p in new:
        if (p.version, p.licensee, p.engine, p.cooker, p.compression, p.chunks, p.flags) != (868, 0, 12791, 0, 0, 0, 1): problems.append(f"{p.title}: a wrong header")
        end = p.exports[0].offset
        for n in p.exports:
            if n.offset != end: wrong(n, "a gap in the file")
            end = n.offset + n.size
            if Ref(n.cls, n.path) in after: wrong(n, "is there twice")
            after[Ref(n.cls, n.path)] = n
        if end != len(p.data): problems.append(f"{p.title}: the file doesn't end after the last object")
    references = Counter()
    for p in new:
        for i in p.imports:
            title = title_of(i.path)
            if title == p.title.lower() or not check.importable(p, i): problems.append(f"{p.title}: {i.path} is an import of itself")
            if title in titles and i.path != title:
                target = after.get(Ref(i.cls, i.path)); references["found"] += 1
                if not target: problems.append(f"{p.title}: {i.cls} {i.path} is not in the other package")
                elif i.cls != "Package" and not target.flags & 1 << 34: problems.append(f"{p.title}: {i.path} is private")
            elif i.path != title: references["outside: " + ("scripts" if title in ORDER else "UDK" if title.startswith(UDK) else title)] += 1
    def exists(ref):                                    # what the original refers to
        if ref in after: return True
        return title_of(ref.path) not in titles and (ref not in before or title_of(ref.path).startswith(UDK))
    for key, n in after.items():
        o = before.get(key)
        if not o:
            if n.name not in ("DummyPreview", "DummyParameters"): wrong(n, "isn't in the original")
            continue
        if n.cls == "Package": continue
        try:
            if n.cls in check.REWRITTEN: check.check_material(o.package, n.package, o, n, {k.path for k in before})
            else: check.check_object(o.package, n.package, o, n, exists, limit, vertices)
        except Broken as e: wrong(n, e)
    gone = Counter(o.cls for key, o in before.items() if key not in after and not title_of(key.path).startswith(UDK) and title_of(key.path) not in ORDER and not o.flags & CLASS_DEFAULT)
    print(f"{len(new)} packages, {len(after):,} objects checked, {len(problems)} problems. References: {dict(references)}. Not in the result: {dict(gone.most_common(60))}")
    for x in problems[:40]: print("  ", x)
    return bool(problems)


if __name__ == "__main__": sys.exit(main(*sys.argv[1:]))
