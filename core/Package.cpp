#include "Package.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>

namespace dummyassets {

namespace {
constexpr std::uint32_t TAG = 0x9E2A83C1;
constexpr int ZLIB = 1;
}

std::string lower(std::string text) {
    std::transform(
        text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(c < 128 ? std::tolower(c) : c); });
    return text;
}

Package::Package(Bytes file, std::string packageTitle) :
    title(std::move(packageTitle)),
    data(std::move(file))
{
    Reader r(data, 0, data.size());
    if (data.size() < 64 || r.u32() != TAG) {
        throw PackageError("not an Unreal package");
    }
    version = r.get<std::uint16_t>();
    licensee = r.get<std::uint16_t>();
    r.skip(4);
    r.rawText();
    const std::size_t flagsAt = r.pos();
    flags = r.u32();
    const std::int32_t nameCount = r.i32();
    const std::int32_t namesAt = r.i32();
    const std::int32_t exportCount = r.i32();
    const std::int32_t exportsAt = r.i32();
    const std::int32_t importCount = r.i32();
    const std::int32_t importsAt = r.i32();
    r.skip(5 * 4);    // depends, guid and thumbnail tables
    const std::size_t guidAt = r.pos();
    r.skip(16);
    r.skip(12 * std::int64_t(r.count(12)));    // generations
    r.skip(8);    // engine and cooker version
    const std::size_t compressionAt = r.pos();
    const std::int32_t compression = r.i32(), chunks = r.count(16);
    if (chunks) {
        if (compression != ZLIB) {
            throw PackageError("the package is compressed");
        }
        decompress(compressionAt, r.pos(), chunks);
        Writer w;
        w.bytes = std::move(data);
        w.patch(flagsAt, flags &= ~PACKAGE_COMPRESSED);
        data = std::move(w.bytes);
    }
    guid = View(data).subspan(guidAt, 16);

    if (nameCount < 0 || exportCount < 0 || importCount < 0) {
        throw PackageError("the header is damaged");
    }
    Reader n(data, static_cast<std::size_t>(std::max(namesAt, 0)), data.size());
    try {
        for (std::int32_t i = 0; i < nameCount; ++i) {
            names.emplace_back(n.text());
            n.skip(8);
        }
    }
    catch (const PackageError&) {
        throw PackageError("the package is encrypted");
    }

    Reader im(data, static_cast<std::size_t>(std::max(importsAt, 0)), data.size());
    for (std::int32_t i = 0; i < importCount; ++i) {
        Object& o = imports.emplace_back();
        o.index = -i - 1;
        o.classPackage = name(im).str();
        o.className = name(im).str();
        o.outer = im.i32();
        o.name = name(im);
    }

    Reader ex(data, static_cast<std::size_t>(std::max(exportsAt, 0)), data.size());
    for (std::int32_t i = 0; i < exportCount; ++i) {
        Object& o = exports.emplace_back();
        o.index = i + 1;
        o.cls = ex.i32();
        o.super = ex.i32();
        o.outer = ex.i32();
        o.name = name(ex);
        o.archetype = ex.i32();
        o.flags = ex.get<std::uint64_t>();
        const std::int64_t size = ex.i32(), offset = licensee >= 22 ? ex.get<std::int64_t>() : ex.i32();
        ex.skip(4);    // export flags
        ex.skip(4 * std::int64_t(ex.count(4)));    // net objects
        ex.skip(20);    // guid, package flags
        if (size < 0 || offset < 0 || static_cast<std::uint64_t>(offset + size) > data.size()) {
            throw PackageError(o.name.str() + " lies outside of the file");
        }
        o.offset = static_cast<std::size_t>(offset);
        o.size = static_cast<std::size_t>(size);
    }
    auto check = [&](std::int32_t i) {
        if (i > exportCount || -std::int64_t(i) > importCount) {
            throw PackageError("the tables refer to an object that does not exist");
        }
    };
    for (const Object& o : imports) {
        check(o.outer);
    }
    for (Object& o : exports) {
        for (std::int32_t i : { o.cls, o.super, o.outer, o.archetype }) {
            check(i);
        }
        o.className = o.cls ? object(o.cls)->name.str() : "Class";
    }
    for (const auto* table : { &imports, &exports }) {
        for (const Object& o : *table) {
            path(o);    // finds circles
        }
    }
}

void Package::decompress(std::size_t compressionAt, std::size_t chunksAt, std::int32_t chunks) {
    struct Chunk {
        std::int32_t offset, size, storedAt, storedSize;
    };
    Reader table(data, chunksAt, data.size());
    std::vector<Chunk> list;
    for (std::int32_t i = 0; i < chunks; ++i) {
        list.push_back({ table.i32(), table.i32(), table.i32(), table.i32() });
    }
    if (list[0].offset < 0 || static_cast<std::size_t>(list[0].offset) > data.size()) {
        throw PackageError("the compressed parts are damaged");
    }

    Bytes out(data.begin(), data.begin() + list[0].offset);
    std::memset(out.data() + compressionAt, 0, std::min<std::size_t>(8, out.size() - compressionAt));
    for (const Chunk& c : list) {
        if (static_cast<std::size_t>(c.offset) != out.size()) {
            throw PackageError("the compressed parts do not fit together");
        }
        Reader r(data, static_cast<std::size_t>(c.storedAt), data.size());
        if (r.u32() != TAG) {
            throw PackageError("a compressed part is damaged");
        }
        const std::int64_t block = r.i32();
        r.skip(4);
        const std::int64_t total = r.i32();
        if (block <= 0 || total < 0) {
            throw PackageError("a compressed part is damaged");
        }
        std::vector<std::pair<std::int32_t, std::int32_t>> blocks;
        for (std::int64_t i = 0; i < (total + block - 1) / block; ++i) {
            const std::int32_t stored = r.i32(), size = r.i32();
            if (size < 0 || size > block) {
                throw PackageError("a compressed part is damaged");
            }
            blocks.emplace_back(stored, size);
        }
        for (const auto& [stored, size] : blocks) {
            const Bytes plain = zlibDecompress(r.take(stored), static_cast<std::size_t>(size));
            out.insert(out.end(), plain.begin(), plain.end());
        }
    }
    data = std::move(out);
}

std::string Package::titleOf(const std::filesystem::path& path) {
    const std::u8string stem = path.stem().u8string();
    std::string title(stem.begin(), stem.end());
    constexpr std::string_view suffix = "_decrypted";
    if (lower(title).ends_with(suffix)) {
        title.resize(title.size() - suffix.size());
    }
    return title;
}

Package Package::load(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        throw PackageError("cannot be opened");
    }
    Bytes bytes(static_cast<std::size_t>(file.tellg()));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file) {
        throw PackageError("cannot be read");
    }
    return Package(std::move(bytes), titleOf(path));
}

const Object* Package::object(std::int32_t i) const {
    return i > 0 ? &exports.at(static_cast<std::size_t>(i) - 1)
        : i < 0  ? &imports.at(static_cast<std::size_t>(-std::int64_t(i)) - 1)
                 : nullptr;
}

std::string Package::path(const Object& o, bool withPackage) const {
    std::string out = o.name.str();
    int depth = 0;
    for (const Object* up = object(o.outer); up; up = object(up->outer)) {
        if (++depth > 64) {
            throw PackageError("the objects contain each other in a circle");
        }
        out = up->name.str() + "." + out;
    }
    return o.index > 0 && withPackage ? title + "." + out : out;
}

Name Package::name(Reader& r) const {
    const std::int32_t index = r.i32(), number = r.i32();
    if (index < 0 || static_cast<std::size_t>(index) >= names.size() || number < 0) {
        throw PackageError("name " + std::to_string(index) + " does not exist");
    }
    return { names[static_cast<std::size_t>(index)].text, number };
}

std::int32_t Package::reference(Reader& r) const {
    const std::int32_t i = r.i32();
    if (i > static_cast<std::int64_t>(exports.size()) || -std::int64_t(i) > static_cast<std::int64_t>(imports.size())) {
        throw PackageError("object " + std::to_string(i) + " does not exist");
    }
    return i;
}

}
