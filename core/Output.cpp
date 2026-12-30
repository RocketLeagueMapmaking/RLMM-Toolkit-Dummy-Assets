#include "Output.hpp"

namespace dummyassets {

namespace {
constexpr std::uint64_t NAME_FLAGS = 0x0007001000000000;
constexpr std::int32_t ENGINE_VERSION = 12791;
template <class... T>
struct Overloaded : T... {
    using T::operator()...;
};
template <class... T>
Overloaded(T...) -> Overloaded<T...>;
}

std::int32_t Output::importObject(const std::string& classPackage, const std::string& className, std::int32_t outer, const Name& name) {
    const auto key = std::make_tuple(outer, lower(className), lower(name.str()));
    if (const auto it = mImportIndex.find(key); it != mImportIndex.end()) {
        return it->second;
    }
    mImports.push_back({ classPackage, className, outer, name });
    return mImportIndex[key] = -static_cast<std::int32_t>(mImports.size());
}

std::int32_t Output::importClass(const std::string& package, const std::string& name) {
    return importObject("Core", "Class", importObject("Core", "Package", 0, package), name);
}

std::int32_t Output::reserve() {
    mExports.emplace_back();
    return static_cast<std::int32_t>(mExports.size());
}

void Output::name(Writer& w, const Name& n) {
    const auto [it, added] = mNameIndex.emplace(n.text, static_cast<std::int32_t>(mNames.size()));
    if (added) {
        mNames.push_back(n.text);
    }
    w.put(it->second, n.number);
}

void Output::properties(Writer& w, const Properties& list, const Resolve& resolve) {
    for (const Property& p : list) {
        name(w, p.name);
        name(w, std::string(typeName(p.kind)) + "Property");
        const std::size_t sizeAt = w.size();
        w.putAs<std::int32_t>(0, p.index);
        if (p.kind == Kind::Struct || p.kind == Kind::Byte) {
            name(w, p.tag);
        }
        const std::size_t start = w.size();
        value(w, p.value, resolve);
        if (p.kind != Kind::Bool) {
            w.patch(sizeAt, static_cast<std::int32_t>(w.size() - start));    // a bool counts as part of the tag
        }
    }
    name(w, {});
}

void Output::value(Writer& w, const Value& v, const Resolve& resolve) {
    std::visit(Overloaded {
                   [&](const Bytes& b) { w.raw(b); },
                   [&](const Name& n) { name(w, n); },
                   [&](const Reference& r) { w.put(resolve(r.index)); },
                   [&](const Properties& list) { properties(w, list, resolve); },
                   [&](const std::shared_ptr<Array>& a) {
                       w.put(a->count);
                       for (const Value& item : a->items) {
                           value(w, item, resolve);
                       }
                   },
                   [&](const std::shared_ptr<Packed>& s) {
                       for (const Value& m : s->members) {
                           value(w, m, resolve);
                       }
                   },
               },
        v.data);
}

void Output::bulk(Export& e, View data) {
    const auto size = static_cast<std::int32_t>(data.size());
    e.body.putAs<std::int32_t>(0, size, size);
    e.bulk.push_back(e.body.size());
    e.body.putAs<std::int32_t>(0);
    e.body.raw(data);
}

Writer Output::summary(std::int32_t size, const std::int32_t (&offsets)[4], View guid) const {
    const auto names = static_cast<std::int32_t>(mNames.size()), exports = static_cast<std::int32_t>(mExports.size());
    Writer w;
    w.putAs<std::uint32_t>(0x9E2A83C1);
    w.putAs<std::uint16_t>(868, 0);
    w.put(size);
    w.text("None");
    w.putAs<std::uint32_t>(1);    // allow download
    w.put(names, offsets[0], exports, offsets[2], static_cast<std::int32_t>(mImports.size()), offsets[1], offsets[3]);
    w.put(size, 0, 0, 0);    // guid tables and thumbnails: none
    w.raw(guid);
    w.put(1, exports, names, exports);    // one generation
    w.put(ENGINE_VERSION, 0, 0, 0);    // not cooked, not compressed
    w.raw(guid.first(4));
    w.put(0, 0);    // no other packages to cook, no texture list
    return w;
}

Bytes Output::finish(View guid) {
    Writer imports;
    for (const Import& i : mImports) {
        name(imports, i.classPackage);
        name(imports, i.className);
        imports.put(i.outer);
        name(imports, i.name);
    }
    for (const Export& e : mExports) {
        Writer unused;
        name(unused, e.name);
    }
    Writer names;
    for (const std::string& n : mNames) {
        names.text(n);
        names.put(NAME_FLAGS);
    }

    constexpr std::size_t ENTRY = 68;
    const auto start = static_cast<std::int32_t>(summary(0, { 0, 0, 0, 0 }, guid).size());
    const auto importsAt = start + static_cast<std::int32_t>(names.size()),
               exportsAt = importsAt + static_cast<std::int32_t>(imports.size());
    const auto dependsAt = exportsAt + static_cast<std::int32_t>(ENTRY * mExports.size());
    const auto size = dependsAt + static_cast<std::int32_t>(4 * mExports.size());

    std::size_t total = static_cast<std::size_t>(size);
    for (const Export& e : mExports) {
        total += e.body.size();
    }
    if (total > INT32_MAX) {
        throw PackageError("the package would be too big");
    }

    Writer w = summary(size, { start, importsAt, exportsAt, dependsAt }, guid);
    w.raw(names.bytes);
    w.raw(imports.bytes);
    std::int32_t offset = size;
    for (Export& e : mExports) {
        w.putAs<std::int32_t>(e.cls, 0, e.outer);
        name(w, e.name);
        w.put(e.archetype, e.flags, static_cast<std::int32_t>(e.body.size()), offset);
        w.zeros(4 + 4 + 16 + 4);    // export flags, net objects, guid, package flags
        for (std::size_t at : e.bulk) {
            e.body.patch(at, offset + static_cast<std::int32_t>(at) + 4);
        }
        offset += static_cast<std::int32_t>(e.body.size());
    }
    w.zeros(4 * mExports.size());    // depends
    for (const Export& e : mExports) {
        w.raw(e.body.bytes);
    }
    return std::move(w.bytes);
}

}
