#include "Schema.hpp"

namespace dummyassets {

namespace {

constexpr const char* TYPES[] = { "Array", "Bool", "Byte", "Class", "Component", "Delegate", "Float", "Int", "Interface", "Map", "Name",
    "Object", "QWord", "Str", "Struct" };

std::string pathOf(const Package& p, std::int32_t reference) {
    return reference ? p.path(*p.object(reference)) : std::string();
}

void skipNames(Reader& r) {
    r.skip(8 * std::int64_t(r.count(8)));
}

// A field starts with its net index, an empty list of properties (a class has none) and the next field of its owner
std::int32_t begin(const Package& p, const Object& o, Reader& r) {
    r.skip(4);
    if (o.className != "Class" && !p.name(r).none()) {
        throw PackageError("unexpected property");
    }
    return p.reference(r);
}

Variable readVariable(const Package& p, const Object& o, Reader& r) {
    Variable v;
    v.name = o.name.str();
    v.kind = kindOf(o.className);
    v.size = r.get<std::uint16_t>();
    r.skip(2);
    const std::uint64_t flags = r.get<std::uint64_t>();
    r.skip(8 + 4);    // category, and the enum that names the elements
    if (flags & 0x20) {
        r.skip(2);    // replicated
    }
    if (p.licensee >= 11) {
        r.rawText();    // its name again
    }
    switch (v.kind) {
    case Kind::Byte:
    case Kind::Struct:
        v.refersTo = pathOf(p, p.reference(r));
        break;
    case Kind::Object:
    case Kind::Component:
    case Kind::Interface:
    case Kind::Class:
        r.skip(v.kind == Kind::Class ? 8 : 4);
        if (p.licensee && r.left() == 8) {
            r.skip(8);    // a name. Older than UELib says, so found by its size
        }
        break;
    case Kind::Bool:
        if (p.licensee > 32) {
            r.skip(4);
        }
        break;
    case Kind::Delegate:
    case Kind::Map:
        r.skip(8);
        break;
    case Kind::Array: {
        const Object* inner = p.object(p.reference(r));
        if (!inner || inner->index < 0) {
            throw PackageError("an array without a type");
        }
        Reader ir = p.reader(*inner);
        begin(p, *inner, ir);
        v.inner = std::make_shared<Variable>(readVariable(p, *inner, ir));
        break;
    }
    default:
        break;
    }
    if (r.left()) {
        throw PackageError(o.name.str() + ": " + std::to_string(r.left()) + " bytes left over");
    }
    return v;
}

void readClassRest(const Package& p, Reader& r) {
    r.skip(4 + 2 + 4);    // probe mask, label table, state flags
    r.skip(12 * std::int64_t(r.count(12)));    // functions by name
    r.skip(4);    // class flags
    if (p.licensee >= 1) {
        r.skip(4);
    }
    r.skip(4 + 8);    // within, config
    r.skip(12 * std::int64_t(r.count(12)));    // components
    r.skip(8 * std::int64_t(r.count(8)));    // interfaces
    for (int i = 0; i < 4; ++i) {
        skipNames(r);    // categories: do not sort, hide, expand, collapse
    }
    r.skip(4);
    skipNames(r);    // class groups
    r.rawText();
    if (p.licensee >= 21) {
        r.rawText();
        r.skip(4);
        skipNames(r);
    }
    r.skip(8 + 4);    // dll, default object
    if (p.licensee) {
        r.skip(12 * std::int64_t(r.count(12)));    // states by name
    }
    if (r.left()) {
        throw PackageError(std::to_string(r.left()) + " bytes left over");
    }
}

std::unique_ptr<Struct> readStruct(const Package& p, const Object& o) {
    Reader r = p.reader(o);
    auto s = std::make_unique<Struct>();
    s->name = o.name.str();
    s->path = p.path(o);
    begin(p, o, r);
    s->super = pathOf(p, p.reference(r));
    r.skip(4);    // source text
    std::int32_t next = p.reference(r);
    r.skip(4 + 4 + 4 + 4);    // C++ text, line, position, size of the code in memory
    r.skip(r.i32());    // the code
    if (o.className == "Class") {
        readClassRest(p, r);
    }
    else {
        s->flags = r.u32();    // then its default values
    }

    for (std::size_t guard = 0; next; ++guard) {
        const Object* child = p.object(next);
        if (child->index < 0 || guard > p.exports.size()) {
            throw PackageError("its variables cannot be followed");
        }
        Reader cr = p.reader(*child);
        next = begin(p, *child, cr);
        if (kindOf(child->className) != Kind::Unknown) {
            s->variables.push_back(readVariable(p, *child, cr));
        }
    }
    return s;
}

}

Kind kindOf(const std::string& type) {
    constexpr std::string_view suffix = "Property";
    if (type.ends_with(suffix)) {
        for (std::size_t i = 0; i < std::size(TYPES); ++i) {
            if (type.compare(0, type.size() - suffix.size(), TYPES[i]) == 0) {
                return static_cast<Kind>(i);
            }
        }
    }
    return Kind::Unknown;
}

const char* typeName(Kind kind) {
    return TYPES[static_cast<std::size_t>(kind)];
}

void Schema::add(Package package) {
    const Package& p = mPackages.emplace_back(std::move(package));
    for (const Object& o : p.exports) {
        // Rocket League's Core has an empty entry that calls itself a class
        if (!o.size || (o.className != "Class" && o.className != "ScriptStruct")) {
            continue;
        }
        const std::string path = p.path(o);
        mPlaces.emplace(lower(path), Place { &p, &o });
        if (o.className == "ScriptStruct") {
            mStructs.emplace(lower(o.name.str()), path);
        }
    }
}

bool Schema::hasPackage(const std::string& title) const {
    for (const Package& p : mPackages) {
        if (lower(p.title) == lower(title)) {
            return true;
        }
    }
    return false;
}

// Classes of Engine that only exist in C++, so that no package declares them. None of them has arrays that matter here
constexpr struct {
    const char *name, *super;
} NATIVE_CLASSES[] = {
    { "StaticMesh", "Core.Object" },
    { "FracturedStaticMesh", "Engine.StaticMesh" },
    { "LevelBase", "Core.Object" },
    { "Level", "Engine.LevelBase" },
    { "PendingLevel", "Engine.LevelBase" },
    { "World", "Core.Object" },
    { "Model", "Core.Object" },
    { "Polys", "Core.Object" },
    { "NavigationMeshBase", "Core.Object" },
    { "LightMapTexture2D", "Engine.Texture2D" },
    { "ShadowMapTexture2D", "Engine.Texture2D" },
    { "ShadowMap1D", "Core.Object" },
    { "ShadowMap2D", "Core.Object" },
};

const Struct* Schema::find(const std::string& path) {
    const std::string key = lower(path);
    if (auto it = mDecoded.find(key); it != mDecoded.end()) {
        return it->second.get();
    }
    const auto place = mPlaces.find(key);
    if (place == mPlaces.end()) {
        for (const auto& [name, super] : NATIVE_CLASSES) {
            if (key == lower(std::string("Engine.") + name)) {
                auto cls = std::make_unique<Struct>();
                cls->name = name;
                cls->path = std::string("Engine.") + name;
                cls->super = super;
                return (mDecoded[key] = std::move(cls)).get();
            }
        }
        return nullptr;
    }
    try {
        return (mDecoded[key] = readStruct(*place->second.package, *place->second.object)).get();
    }
    catch (const PackageError& e) {
        throw PackageError("the declaration of " + path + " cannot be read: " + e.what());
    }
}

const Struct* Schema::findStruct(const std::string& name) {
    const auto it = mStructs.find(lower(name));
    return it == mStructs.end() ? nullptr : find(it->second);
}

std::vector<const Struct*> Schema::chain(const Struct* s) {
    std::vector<const Struct*> out;
    for (; s && out.size() < 64; s = find(s->super)) {
        out.push_back(s);
    }
    return out;
}

const Variable* Schema::variable(const Struct* s, const std::string& name) {
    const std::string wanted = lower(name);
    for (const Struct* c : chain(s)) {
        for (const Variable& v : c->variables) {
            if (lower(v.name) == wanted) {
                return &v;
            }
        }
    }
    return nullptr;
}

bool Schema::isA(const Struct* s, const std::string& name) {
    if (!s) {
        return false;
    }
    auto [it, added] = mBases.try_emplace(s);
    if (added) {
        for (const Struct* c : chain(s)) {
            it->second.insert(lower(c->name));
        }
    }
    return it->second.contains(lower(name));
}

std::size_t Schema::check(std::vector<std::string>& errors) {
    std::size_t good = 0;
    for (const auto& [path, place] : mPlaces) {
        try {
            find(path);
            good++;
        }
        catch (const PackageError& e) {
            errors.push_back(e.what());
        }
    }
    return good;
}

}
