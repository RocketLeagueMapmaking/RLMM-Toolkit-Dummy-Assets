#include "Properties.hpp"

namespace dummyassets {

namespace {

Value bytesOf(auto number) {
    Writer w;
    w.put(number);
    return { std::move(w.bytes) };
}

Value copy(View v) {
    return { Bytes(v.begin(), v.end()) };
}

// How big a value is that never changes its size and has no names or references in it. Otherwise 0
std::size_t plainSize(Kind k) {
    return k == Kind::Int || k == Kind::Float ? 4 : k == Kind::QWord ? 8 : k == Kind::Bool ? 1 : 0;
}

}

Property makeInt(const char* name, std::int32_t value) {
    return { name, Kind::Int, 0, {}, bytesOf(value) };
}
Property makeReference(const char* name, std::int32_t reference) {
    return { name, Kind::Object, 0, {}, { Reference { reference } } };
}
Property makeEnum(const char* name, const char* type, const char* value) {
    return { name, Kind::Byte, 0, type, { Name(value) } };
}
Property makeStruct(const char* name, const char* type, Value value) {
    return { name, Kind::Struct, 0, type, std::move(value) };
}
Property makeArray(const char* name, std::vector<Value> items) {
    const auto count = static_cast<std::int32_t>(items.size());
    return { name, Kind::Array, 0, {}, { std::make_shared<Array>(Array { count, std::move(items) }) } };
}

Property* find(Properties& list, std::string_view name) {
    for (Property& p : list) {
        if (!p.index && !p.name.number && p.name.text == name) {
            return &p;
        }
    }
    return nullptr;
}

std::int32_t intOf(Properties& list, std::string_view name, std::int32_t otherwise) {
    const Property* p = find(list, name);
    const Bytes* b = p && p->kind == Kind::Int ? std::get_if<Bytes>(&p->value.data) : nullptr;
    if (b && b->size() == 4) {
        std::memcpy(&otherwise, b->data(), 4);
    }
    return otherwise;
}

std::string nameOf(Properties& list, std::string_view name) {
    const Property* p = find(list, name);
    const Name* n = p ? std::get_if<Name>(&p->value.data) : nullptr;
    return n ? n->str() : "";
}

std::int32_t referenceOf(Properties& list, std::string_view name) {
    const Property* p = find(list, name);
    const Reference* r = p ? std::get_if<Reference>(&p->value.data) : nullptr;
    return r ? r->index : 0;
}

bool PropertyReader::packed(const Struct* s, std::uint32_t flag) {
    for (const Struct* c : mSchema.chain(s)) {
        if (c->flags & flag) {
            return true;
        }
    }
    return false;
}

const Struct* PropertyReader::structOf(const Variable* v, const std::string* tag) {
    const Struct* s = v && v->kind == Kind::Struct ? mSchema.find(v->refersTo) : nullptr;
    return !s && tag ? mSchema.findStruct(*tag) : s;
}

Properties PropertyReader::read(Reader& r, const Struct* owner) {
    Properties out;
    for (Name name; !(name = mPackage.name(r)).none();) {
        Property prop;
        prop.name = name;
        const std::string type = mPackage.name(r).str();
        prop.kind = kindOf(type);
        const std::int32_t size = r.i32();
        prop.index = r.i32();
        if (prop.kind == Kind::Unknown || size < 0) {
            throw PackageError("no property is of type " + type);
        }
        if (prop.kind == Kind::Struct || prop.kind == Kind::Byte) {
            prop.tag = mPackage.name(r);
        }
        if (prop.kind == Kind::Bool) {
            prop.value = copy(r.take(1));
            out.push_back(std::move(prop));
            continue;
        }

        const Variable* declared = mSchema.variable(owner, name.str());
        const std::string where = (owner ? owner->name + "." : "") + name.str();
        const std::size_t start = r.pos();
        if (prop.kind == Kind::Struct && packed(structOf(declared, &prop.tag.text))) {
            prop.value = readStruct(r, declared, &prop.tag.text);    // as the engine does: some tools write wrong sizes for these
            out.push_back(std::move(prop));
            continue;
        }
        r.skip(size);    // limited to this value, so that a wrong type cannot spoil the rest
        Reader inner(mPackage.data, start, start + static_cast<std::size_t>(size));
        try {
            const std::string tag = prop.tag.str();
            prop.value = value(inner, declared, prop.kind, size, &tag);
            if (inner.left()) {
                throw PackageError(std::to_string(inner.left()) + " bytes left over");
            }
            if (prop.kind != Kind::Delegate) {
                out.push_back(std::move(prop));
            }
        }
        catch (const PackageError& e) {
            mReport(where + ": " + e.what());
        }
    }
    return out;
}

Value PropertyReader::value(Reader& r, const Variable* v, Kind kind, std::int64_t size, const std::string* tag) {
    if (v && v->kind != kind) {
        v = nullptr;    // it had another type when it was saved
    }
    if (const std::size_t plain = plainSize(kind)) {
        return copy(r.take(static_cast<std::int64_t>(plain)));
    }
    switch (kind) {
    case Kind::Str:
        return copy(r.rawText());
    case Kind::Name:
        return { mPackage.name(r) };
    case Kind::Byte:
        if (size == 8 || (size < 0 && v && !v->refersTo.empty())) {
            return { mPackage.name(r) };
        }
        return copy(r.take(1));
    case Kind::Delegate:    // functions of the game: nothing to refer to
        mPackage.reference(r);
        mPackage.name(r);
        return { std::make_shared<Packed>(Packed { { Value { Reference {} }, Value { Name() } } }) };
    case Kind::Struct:
        return readStruct(r, v, tag);
    case Kind::Array:
        return readArray(r, v);
    case Kind::Map:
        throw PackageError("maps cannot be read");
    default:
        return { Reference { mPackage.reference(r) } };
    }
}

Value PropertyReader::readStruct(Reader& r, const Variable* v, const std::string* tag) {
    const Struct* s = structOf(v, tag);
    if (!s && !tag) {
        throw PackageError("the struct " + (v ? v->refersTo : std::string()) + " is not in the script packages");
    }
    const bool always = packed(s);
    if (!always && !(mPackage.cooked() && packed(s, Struct::PACKED_COOKED))) {
        return { read(r, s) };
    }

    // The struct's own variables come before those of what it is based on: a Plane starts with W.
    // The output is not cooked, so what is only packed in cooked packages gets its names back.
    Properties named;
    std::vector<Value> members;
    for (const Struct* c : mSchema.chain(s)) {
        for (const Variable& m : c->variables) {
            for (int i = 0; i < m.size; ++i) {
                Value one = value(r, &m, m.kind, -1, nullptr);
                if (always) {
                    members.push_back(std::move(one));
                }
                else if (m.kind != Kind::Delegate) {
                    named.push_back({ m.name, m.kind, i, m.refersTo.empty() ? Name() : Name(m.refersTo.substr(m.refersTo.rfind('.') + 1)),
                        std::move(one) });
                }
            }
        }
    }
    if (always) {
        return { std::make_shared<Packed>(Packed { std::move(members) }) };
    }
    return { std::move(named) };
}

Value PropertyReader::readArray(Reader& r, const Variable* v) {
    auto out = std::make_shared<Array>();
    out->count = r.count();
    if (!out->count) {
        return { out };
    }
    if (!v) {
        throw PackageError("the type of the array is not in the script packages");
    }
    const Kind kind = v->inner->kind;
    if (const std::size_t plain = plainSize(kind)) {
        out->items.push_back(copy(r.take(std::int64_t(plain) * out->count)));
        return { out };
    }
    if (kind == Kind::Byte) {    // numbers, or names of an enum. The size tells which
        const bool names = r.left() == 8 * static_cast<std::size_t>(out->count);
        if (!names) {
            out->items.push_back(copy(r.take(out->count)));
        }
        else {
            for (std::int32_t i = 0; i < out->count; ++i) {
                out->items.push_back({ mPackage.name(r) });
            }
        }
        return { out };
    }
    for (std::int32_t i = 0; i < out->count; ++i) {
        out->items.push_back(value(r, v->inner.get(), kind, -1, nullptr));
    }
    return { out };
}

}
