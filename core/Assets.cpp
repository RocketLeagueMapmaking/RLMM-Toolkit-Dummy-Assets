#include "Assets.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <system_error>

namespace dummyassets {

bool isMaterial(const Object* o) {
    return !o || o->className.starts_with("Material") || o->className == "DecalMaterial";
}

namespace {

struct Bulk {
    std::uint32_t flags;
    std::int32_t size, storedSize;
    std::int64_t offset;
    View data;
};    // no data if it is in another file or compressed

// The header of bulk data. UDK has the file offset in it, Rocket League only if the data is in another file
struct BulkLayout {
    int offsetInline, offsetSeparate;
};
constexpr BulkLayout BULK_LAYOUTS[] = { { 0, 8 }, { 4, 4 }, { 8, 8 } };

constexpr std::uint32_t SEPARATE = 0x1, ZLIB = 0x2, LZO = 0x10, LZX = 0x80;

Bulk readBulk(Reader& r, const BulkLayout& layout) {
    Bulk b { r.u32(), r.i32(), r.i32(), 0, {} };
    const bool separate = b.flags & SEPARATE;
    const int offset = separate ? layout.offsetSeparate : layout.offsetInline;
    if (offset) {
        b.offset = offset == 8 ? r.get<std::int64_t>() : r.i32();
    }
    if (separate) {
        return b;
    }
    if (offset && b.offset != static_cast<std::int64_t>(r.pos())) {
        throw PackageError("invalid bulk data offset");
    }
    const View data = r.take(b.storedSize);
    if (!(b.flags & (ZLIB | LZO | LZX))) {
        b.data = data;
    }
    return b;
}

// Tries each layout, and takes the first in which everything fits
template <class Read>
auto withLayouts(const Reader& start, Read read) {
    std::string firstError;
    for (const BulkLayout& layout : BULK_LAYOUTS) {
        Reader r = start;
        try {
            return read(r, layout);
        }
        catch (const PackageError& e) {
            if (firstError.empty()) {
                firstError = e.what();
            }
        }
    }
    throw PackageError(firstError);
}

// The array has to follow, with elements of this size
std::size_t arrayCount(Reader& r, std::int32_t elementSize) {
    const std::int32_t size = r.i32(), count = r.count(static_cast<std::size_t>(elementSize));
    if (size != elementSize && count) {
        throw PackageError("unexpected element size");
    }
    return static_cast<std::size_t>(count);
}

float fromHalf(std::uint16_t h) {
    const int exponent = h >> 10 & 31, mantissa = h & 1023;
    const float value = exponent ? std::ldexp(static_cast<float>(1024 + mantissa), exponent - 25) : std::ldexp(static_cast<float>(mantissa), -24);
    return h & 0x8000 ? -value : value;
}

// Always valid numbers
Bounds readBounds(Reader& r) {
    auto bounds = r.get<Bounds>();
    for (float& x : bounds.extent) {
        x = std::isfinite(x) ? std::abs(x) : 0;
    }
    for (float& x : bounds.origin) {
        if (!std::isfinite(x)) {
            x = 0;
        }
    }
    if (!std::isfinite(bounds.radius)) {
        bounds.radius = std::hypot(bounds.extent[0], bounds.extent[1], bounds.extent[2]);
    }
    return bounds;
}

void checkPosition(const Mesh::Vec& position) {
    if (!std::all_of(position.begin(), position.end(), [](float x) { return std::isfinite(x); })) {
        throw PackageError("invalid vertex position");
    }
}

// Up to the first section
void skipCollision(Reader& r, const BulkLayout& layout) {
    r.skip(24);    // the box of the collision tree
    for (int k = 0; k < 2; ++k) {
        const std::int64_t size = r.i32();
        r.skip(size * r.i32());
    }    // its nodes and triangles
    r.skip(5 * 4);
    if (r.count()) {    // levels of detail
        readBulk(r, layout);
    }
    else {
        throw PackageError("no level of detail");
    }
}

std::vector<Mesh::Section> readSections(const Package& package, Reader& r) {
    std::vector<Mesh::Section> out;
    const std::int32_t sections = r.count(41);
    if (sections > 255) {
        throw PackageError("too many sections");
    }
    std::int64_t next = 0;
    for (std::int32_t s = 0; s < sections; ++s) {
        Mesh::Section& section = out.emplace_back();
        section.material = package.reference(r);
        if (!isMaterial(package.object(section.material))) {
            throw PackageError("invalid material reference");
        }
        section.collision = r.i32();
        section.oldCollision = r.i32();
        section.shadow = r.i32();
        const std::int32_t first = r.i32(), count = r.i32();
        // Without triangles, it is 0 instead
        if (count < 0 || (first != next && count > 0)) {
            throw PackageError("the sections do not follow each other");
        }
        section.triangles = static_cast<std::size_t>(count);
        next += 3 * std::int64_t(count);
        r.skip(3 * 4);
        r.skip(8 * std::int64_t(r.count(8)));
        r.skip(1);
    }
    r.skip(8);    // the positions of the vertices come next
    if (sections && r.i32() != 12) {
        throw PackageError("unexpected data after the sections");
    }
    return out;
}

// Gives every section at least one triangle, so that its material slot exists in UDK as well. The added ones have no area
void fillEmptySections(Mesh& mesh) {
    std::size_t first = 0;
    for (Mesh::Section& section : mesh.sections) {
        if (!section.triangles) {
            mesh.triangles.insert(mesh.triangles.begin() + static_cast<std::ptrdiff_t>(first), Triangle {});
            section.triangles = 1;
            section.collision = section.oldCollision = 0;
        }
        first += section.triangles;
    }
}

// `r` is behind the size of the elements
void readVertices(Reader& r, Mesh& mesh, bool onlySizes) {
    const auto count = static_cast<std::size_t>(r.count(12));
    mesh.vertices.resize(count);
    if (onlySizes) {
        r.skip(12 * std::int64_t(count));
    }
    else {
        for (Mesh::Vertex& v : mesh.vertices) {
            v.position = r.get<Mesh::Vec>();
            checkPosition(v.position);
        }
    }

    mesh.uvSets = r.i32();
    r.skip(8);
    mesh.fullPrecision = r.i32() != 0;
    if (mesh.uvSets < 1 || mesh.uvSets > Mesh::MAX_UV_SETS) {
        throw PackageError("unexpected number of UV sets");
    }
    const std::int32_t stride = 8 + (mesh.fullPrecision ? 8 : 4) * mesh.uvSets;
    if (arrayCount(r, stride) != count) {
        throw PackageError("the vertices do not fit together");
    }
    if (onlySizes) {
        r.skip(std::int64_t(stride) * std::int64_t(count));
    }
    else {
        for (Mesh::Vertex& v : mesh.vertices) {
            v.tangent = r.get<Mesh::Packed>();
            v.normal = r.get<Mesh::Packed>();
            for (std::size_t k = 0; k < static_cast<std::size_t>(mesh.uvSets); ++k) {
                for (float& x : v.uv[k]) {
                    x = mesh.fullPrecision ? r.get<float>() : fromHalf(r.get<std::uint16_t>());
                }
            }
        }
    }

    r.skip(4);
    const std::int32_t colors = r.i32();
    if (colors) {
        const std::size_t stored = arrayCount(r, 4);
        if (colors < 0 || stored != static_cast<std::size_t>(colors)) {
            throw PackageError("the vertex colors do not fit");
        }
        // Some meshes still have those of an earlier version. Vertices use the color at their own position
        Reader at = r;
        r.skip(4 * std::int64_t(stored));
        mesh.hasColors = stored >= count;
        for (std::size_t k = 0; mesh.hasColors && k < count; ++k) {
            mesh.vertices[k].color = at.u32();
        }
    }
    r.skip(4);

    const std::int32_t indexSize = Reader(r).i32();
    if (indexSize != 2 && indexSize != 4) {
        throw PackageError("unexpected index size");
    }
    const std::size_t indices = arrayCount(r, indexSize);
    std::size_t triangles = 0;
    for (const Mesh::Section& s : mesh.sections) {
        triangles += s.triangles;
    }
    if (indices < 3 * triangles) {
        throw PackageError("triangles are missing");
    }
    mesh.triangles.resize(triangles);    // a few meshes have some more, which no section uses
    if (!onlySizes) {
        for (Triangle& t : mesh.triangles) {
            for (std::uint32_t& i : t) {
                i = indexSize == 2 ? r.get<std::uint16_t>() : r.u32();
                if (i >= count) {
                    throw PackageError("invalid vertex index");
                }
            }
        }
    }
    if (triangles) {
        fillEmptySections(mesh);
    }
}

// What draws a part of a skeletal mesh
struct SkeletalChunk {
    std::size_t firstVertex = 0, vertices = 0;
    std::vector<std::uint16_t> bones;
};

SkeletalChunk readChunk(Reader& r) {
    constexpr std::int64_t RIGID = 61, SOFT = 68;    // the source vertices, which the game's packages do not have
    SkeletalChunk chunk;
    chunk.firstVertex = static_cast<std::size_t>(r.count(0));
    r.skip(RIGID * r.count(RIGID));
    r.skip(SOFT * r.count(SOFT));
    for (std::int32_t n = r.count(2); n; --n) {
        chunk.bones.push_back(r.get<std::uint16_t>());
    }
    chunk.vertices = static_cast<std::size_t>(r.count(0)) + static_cast<std::size_t>(r.count(0));
    r.skip(4);    // the most influences
    return chunk;
}

// The first level of detail
void readSkeletalGeometry(Reader& r, const BulkLayout& layout, SkeletalMesh& out, bool hasColors, bool onlySizes) {
    Mesh& mesh = out.mesh = {};
    out.drawnVertices = 0;
    if (!r.count()) {
        throw PackageError("no level of detail");
    }
    std::vector<std::size_t> chunkOf, firstIndex;
    std::size_t triangles = 0;
    for (std::int32_t n = r.count(13); n; --n) {
        Mesh::Section& section = mesh.sections.emplace_back();
        section.material = r.get<std::int16_t>();
        chunkOf.push_back(r.get<std::uint16_t>());
        firstIndex.push_back(static_cast<std::size_t>(r.count(0)));
        section.triangles = static_cast<std::size_t>(r.count(0));
        triangles += section.triangles;
        r.skip(1);
    }
    r.skip(4);
    const auto indexSize = r.get<std::uint8_t>();
    if (indexSize != 2 && indexSize != 4) {
        throw PackageError("unexpected index size");
    }
    const std::size_t indexCount = arrayCount(r, indexSize);
    if (3 * triangles > indexCount) {
        throw PackageError("triangles are missing");
    }
    const Reader indices = r;
    r.skip(std::int64_t(indexSize) * std::int64_t(indexCount));
    r.skip(2 * std::int64_t(r.count(2)));    // the bones that are used

    std::vector<SkeletalChunk> chunks;
    for (std::int32_t n = r.count(28); n; --n) {
        chunks.push_back(readChunk(r));
    }
    r.skip(8);
    const View required = r.take(r.count());
    out.requiredBones.assign(required.begin(), required.end());
    readBulk(r, layout);    // the points of the source
    r.skip(4);

    mesh.uvSets = r.i32();
    mesh.fullPrecision = r.i32() != 0;
    r.skip(4 + 24);    // how positions would be compressed
    if (mesh.uvSets < 1 || mesh.uvSets > Mesh::MAX_UV_SETS) {
        throw PackageError("unexpected number of UV sets");
    }
    const std::int32_t stride = 28 + (mesh.fullPrecision ? 8 : 4) * mesh.uvSets;
    mesh.vertices.resize(arrayCount(r, stride));
    if (onlySizes) {
        r.skip(std::int64_t(stride) * std::int64_t(mesh.vertices.size()));
    }
    else {
        for (Mesh::Vertex& v : mesh.vertices) {
            v.tangent = r.get<Mesh::Packed>();
            v.normal = r.get<Mesh::Packed>();
            v.bones = r.get<Mesh::Packed>();
            v.weights = r.get<Mesh::Packed>();
            v.position = r.get<Mesh::Vec>();
            checkPosition(v.position);
            for (std::size_t k = 0; k < static_cast<std::size_t>(mesh.uvSets); ++k) {
                for (float& x : v.uv[k]) {
                    x = mesh.fullPrecision ? r.get<float>() : fromHalf(r.get<std::uint16_t>());
                }
            }
        }
    }
    if (hasColors) {
        if (arrayCount(r, 4) != mesh.vertices.size()) {
            throw PackageError("the vertex colors do not fit");
        }
        mesh.hasColors = true;
        for (Mesh::Vertex& v : mesh.vertices) {
            v.color = r.u32();
        }
    }

    for (std::size_t s = 0; s < mesh.sections.size(); ++s) {
        Mesh::Section& section = mesh.sections[s];
        if (chunkOf[s] >= chunks.size() || firstIndex[s] + 3 * section.triangles > indexCount) {
            throw PackageError("the sections do not fit");
        }
        const SkeletalChunk& chunk = chunks[chunkOf[s]];
        out.drawnVertices += std::min(chunk.vertices, 3 * section.triangles);
        section.bones = chunk.bones;
        if (std::any_of(chunk.bones.begin(), chunk.bones.end(), [&](std::uint16_t b) { return b >= out.bones.size(); })) {
            throw PackageError("a bone does not exist");
        }
        const std::size_t first = mesh.triangles.size();
        mesh.triangles.resize(first + section.triangles);
        if (onlySizes) {
            continue;
        }
        Reader at = indices;
        at.skip(std::int64_t(indexSize) * std::int64_t(firstIndex[s]));
        for (std::size_t t = first; t < mesh.triangles.size(); ++t) {
            for (std::uint32_t& i : mesh.triangles[t]) {
                i = indexSize == 2 ? at.get<std::uint16_t>() : at.u32();
                if (i < chunk.firstVertex || i >= chunk.firstVertex + chunk.vertices || i >= mesh.vertices.size()) {
                    throw PackageError("invalid vertex index");
                }
                const Mesh::Vertex& v = mesh.vertices[i];
                for (std::size_t k = 0; k < 4; ++k) {
                    if (v.weights[k] && v.bones[k] >= chunk.bones.size()) {
                        throw PackageError("invalid bone index");
                    }
                }
            }
        }
    }
}

}

// ---------- textures ----------

const std::filesystem::path& TextureCaches::find(const std::string& name) {
    const auto [it, isNew] = mFound.try_emplace(name);
    // It comes from the package, so it must not lead out of the folder
    if (isNew && !name.empty() && name != "None" && name.find_first_of("/\\:") == std::string::npos) {
        for (const std::filesystem::path& folder : mFolders) {
            const std::filesystem::path path = folder / (name + ".tfc");
            std::error_code error;
            if (!folder.empty() && std::filesystem::is_regular_file(path, error)) {
                it->second = path;
                break;
            }
        }
    }
    return it->second;
}

Bytes TextureCaches::read(const std::string& name, std::int64_t offset, std::size_t storedSize, std::size_t size) {
    std::ifstream file(find(name), std::ios::binary | std::ios::ate);
    if (!file || static_cast<std::int64_t>(file.tellg()) - offset < static_cast<std::int64_t>(storedSize)) {
        throw PackageError(name + ".tfc is too short");
    }
    Bytes stored(storedSize);
    file.seekg(offset);
    file.read(reinterpret_cast<char*>(stored.data()), static_cast<std::streamsize>(stored.size()));
    if (!file) {
        throw PackageError(name + ".tfc cannot be read");
    }
    Reader r(stored, 0, stored.size());
    Bytes data = readCompressed(r);
    if (data.size() != size) {
        throw PackageError(name + ".tfc does not belong to this version of the package");
    }
    return data;
}

std::vector<Mip> readMips(Reader start) {
    return withLayouts(start, [](Reader& r, const BulkLayout& layout) {
        readBulk(r, layout);    // the source picture
        std::vector<Mip> out;
        const std::int32_t n = r.count(20);
        if (n > 16) {
            throw PackageError("too many mips");
        }
        for (std::int32_t k = 0; k < n; ++k) {
            const Bulk b = readBulk(r, layout);
            const std::int32_t width = r.i32(), height = r.i32();
            if (width < 1 || height < 1 || width > 16384 || height > 16384) {
                throw PackageError("invalid mip size");
            }
            if (!b.data.empty()) {
                out.push_back({ width, height, b.data, 0, b.data.size(), b.data.size() });
            }
            // The game does not have the largest versions of some textures. They have no size and no position
            else if (b.flags & SEPARATE && b.flags & ZLIB && b.size > 0 && b.storedSize > 0 && b.offset >= 0) {
                out.push_back({ width, height, {}, b.offset, static_cast<std::size_t>(b.storedSize), static_cast<std::size_t>(b.size) });
            }
        }
        r.skip(16);    // the cache's id has to fit as well
        return out;
    });
}

// ---------- meshes ----------

MeshSource readMesh(const Package& package, Reader r, std::string& problem, bool onlySizes) {
    MeshSource out;
    out.bounds = readBounds(r);
    try {
        out.body = package.reference(r);
        Reader vertices = withLayouts(r, [&](Reader& at, const BulkLayout& layout) {
            skipCollision(at, layout);
            out.mesh.sections = readSections(package, at);
            return at;
        });
        if (!out.mesh.sections.empty()) {
            readVertices(vertices, out.mesh, onlySizes);
        }
    }
    catch (const PackageError& e) {
        problem = e.what();
        out.mesh.vertices.clear();
        out.mesh.triangles.clear();
    }
    return out;
}

SkeletalMesh readSkeletalMesh(const Package& package, Reader r, bool hasColors, std::string& problem, bool onlySizes) {
    SkeletalMesh out;
    out.bounds = readBounds(r);
    for (std::int32_t n = r.count(4); n; --n) {
        out.materials.push_back(package.reference(r));
        if (!isMaterial(package.object(out.materials.back()))) {
            throw PackageError("invalid material reference");
        }
    }
    out.origin = r.get<std::array<float, 3>>();
    out.rotation = r.get<std::array<std::int32_t, 3>>();
    for (std::int32_t n = r.count(52); n; --n) {
        Bone& b = out.bones.emplace_back();
        b.name = package.name(r);
        b.flags = r.u32();
        b.pose = r.get<std::array<float, 7>>();
        b.children = r.i32();
        b.parent = r.i32();
        b.color = r.u32();
    }
    if (out.bones.empty()) {
        throw PackageError("no skeleton");
    }
    for (const Bone& b : out.bones) {
        if (b.parent < 0 || static_cast<std::size_t>(b.parent) >= out.bones.size()) {
            throw PackageError("invalid skeleton");
        }
    }
    out.depth = r.i32();

    try {
        withLayouts(r, [&](Reader& at, const BulkLayout& layout) {
            readSkeletalGeometry(at, layout, out, hasColors, onlySizes);
            return true;
        });
    }
    catch (const PackageError& e) {
        problem = e.what();
        out.mesh = {};
        out.requiredBones.clear();
        for (std::size_t i = 0; i < std::min<std::size_t>(out.bones.size(), 256); ++i) {
            out.requiredBones.push_back(static_cast<std::uint8_t>(i));
        }
    }
    return out;
}

}
