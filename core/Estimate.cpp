#include "Estimate.hpp"

#include <algorithm>
#include <deque>
#include <fstream>
#include <functional>
#include <set>

#include "Image.hpp"

namespace dummyassets {

namespace {

// The sizes in UDK's format are those that Output and Converter write
constexpr std::size_t EXPORT_SIZE = 68 + 4, IMPORT_SIZE = 28, PROPERTY_SIZE = 40;    // table entries, and a number or enum
constexpr std::size_t HEADER_SIZE = 2500;    // with the names and imports that the generator adds
constexpr std::size_t OBJECT_EXTRA = 16;    // empty data after the properties
constexpr std::size_t MATERIAL_EXTRA = 900;    // two nodes, their inputs, and the data after the properties
constexpr std::size_t PARAMETER_EXTRA = 160;    // its position, and the connection to a node
constexpr std::size_t REPORT_SIZE = 600, REPORT_CLASS_SIZE = 12;
constexpr std::size_t SPLIT_EXTRA = 100;    // names and imports that an object adds to the package that it gets into

constexpr std::size_t WHOLE_FILE_SIZE = 1 << 20;    // smaller packages are read at once
constexpr std::size_t LARGE_OBJECT_SIZE = 1 << 14;    // worth a look at how much of it is properties

// Reads a package in parts. What was not read is zero
class PartialPackage {
public:
    explicit PartialPackage(const std::filesystem::path& path) :
        mFile(path, std::ios::binary | std::ios::ate),
        mPackage(open(path)) {}

    const Package& package() const { return mPackage; }

    Reader reader(const Object& o) {
        if (!mIsComplete) {
            read(mPackage.data, o.offset, o.size);
        }
        return mPackage.reader(o);
    }

private:
    Package open(const std::filesystem::path& path) {
        if (!mFile) {
            throw PackageError("cannot be opened");
        }
        const auto size = static_cast<std::size_t>(mFile.tellg());
        if (size > WHOLE_FILE_SIZE) {
            Bytes data(size);
            read(data, 0, 12);
            const std::size_t tables = Reader(data, 8, 12).u32();
            if (tables < size) {
                read(data, 0, tables);
                try {
                    Package package(std::move(data), Package::titleOf(path));
                    if (package.tablesEnd <= tables) {
                        return package;
                    }
                }
                catch (const PackageError&) {
                }    // Compressed, or the tables are somewhere else
            }
        }
        mIsComplete = true;
        return Package::load(path);
    }

    void read(Bytes& data, std::size_t offset, std::size_t size) {
        mFile.seekg(static_cast<std::streamoff>(offset));
        mFile.read(reinterpret_cast<char*>(data.data() + offset), static_cast<std::streamsize>(size));
        if (!mFile) {
            throw PackageError("cannot be read");
        }
    }

    std::ifstream mFile;
    bool mIsComplete = false;
    Package mPackage;
};

struct SkippedProperties {
    std::string format, cache;    // of a texture
    std::size_t movie = 0;    // the size of a Flash movie, which is left out
    bool hasVertexColors = false;    // of a skeletal mesh
};

// Behind the properties. They have their size, so it does not take any declarations
SkippedProperties skipProperties(const Package& package, const Object& object, Reader& r) {
    if (object.flags & HAS_STACK) {
        const std::int32_t node = r.i32();
        r.skip(4 + 4 + 2);
        r.skip(4 + (node ? 4 : 0));
    }
    r.skip(4);    // net index
    SkippedProperties out;
    for (Name name = package.name(r); !name.none(); name = package.name(r)) {
        const std::string type = package.name(r).text;
        const std::int32_t size = r.i32();
        r.skip(4);
        if (!type.ends_with("Property") || size < 0) {
            throw PackageError("invalid property");
        }
        if (type == "StructProperty" || type == "ByteProperty") {
            r.skip(8);
        }
        if (type == "BoolProperty") {
            const bool isOn = r.get<std::uint8_t>();
            out.hasVertexColors |= isOn && name.text == "bHasVertexColors";
            continue;
        }
        const std::size_t next = r.pos() + static_cast<std::size_t>(size);
        if (name.text == "Format" && size == 8) {
            out.format = package.name(r).str();
        }
        else if (name.text == "TextureFileCacheName" && size == 8) {
            out.cache = package.name(r).str();
        }
        else if (name.text == "RawData") {
            out.movie = static_cast<std::size_t>(size);
        }
        r.seek(next);
    }
    return out;
}

// Of any other object
std::size_t sizeOf(PartialPackage& file, const Object& object) {
    if (object.size > LARGE_OBJECT_SIZE) {
        const Reader start = file.reader(object);
        for (int reference : { 0, 4 }) {    // components start with one
            Reader r = start;
            try {
                r.skip(reference);
                const SkippedProperties skipped = skipProperties(file.package(), object, r);
                return r.pos() - object.offset - (object.className == "SwfMovie" ? skipped.movie : 0);
            }
            catch (const PackageError&) {
            }
        }
    }
    return object.size;
}

bool isTexture(const std::string& cls) {
    return cls.find("Texture") != std::string::npos && !cls.starts_with("Material") && cls.find("Cube") == std::string::npos
        && cls.find("RenderTarget") == std::string::npos && cls.find("ScriptedTexture") == std::string::npos;
}

std::size_t skeletalMeshSize(const PackageContent::MeshSize& mesh, const Options& options) {
    const auto size = [&](std::size_t vertices, std::size_t triangles, std::size_t sections) {
        return maxSkeletalMeshSize(vertices, triangles, sections, mesh.bones, mesh.materials, mesh.uvSets, mesh.fullPrecision, mesh.hasColors);
    };
    if (options.maxVertices == NO_FACES) {
        return size(0, 0, 0);
    }
    const std::size_t slices = std::max({ mesh.sections, mesh.materials, std::size_t(1) });
    const std::size_t box = maxSkeletalMeshSize(24 * slices, 12 * slices, slices, mesh.bones, mesh.materials, 2, false, false);
    if (options.maxVertices == BOXES) {
        return box;
    }
    const auto limit = static_cast<std::size_t>(options.maxVertices);
    return std::max(box, mesh.vertices <= limit ? size(mesh.drawnVertices, mesh.triangles, mesh.sections)
                                                : size(limit, std::min(mesh.triangles, 2 * limit), mesh.sections));
}

std::size_t meshSize(const PackageContent::MeshSize& mesh, const Options& options) {
    if (mesh.bones) {
        return skeletalMeshSize(mesh, options);
    }
    const std::size_t box = maxMeshSize(24 * std::max<std::size_t>(mesh.sections, 1), 12 * std::max<std::size_t>(mesh.sections, 1),
        std::max<std::size_t>(mesh.sections, 1), 2, false, false);
    const auto geometry = [&](std::size_t vertices, std::size_t triangles) {
        return std::max(box, maxMeshSize(vertices, triangles, mesh.sections, mesh.uvSets, mesh.fullPrecision, mesh.hasColors));
    };
    if (options.maxVertices == NO_FACES) {
        const std::size_t slots = std::max<std::size_t>(mesh.sections, 1);
        return maxMeshSize(3 * slots, slots, slots, 2, false, false);
    }
    if (options.maxVertices == BOXES) {
        return box;
    }
    const auto limit = static_cast<std::size_t>(options.maxVertices);
    return mesh.vertices <= limit ? geometry(mesh.vertices, mesh.triangles) : geometry(limit, std::min(mesh.triangles, 2 * limit));
}

std::size_t textureSize(const PackageContent::TextureSize& texture, const Options& options, TextureCaches& caches) {
    constexpr std::size_t MIP_EXTRA = 24, EMPTY = 80;
    if (options.maxTexture == NO_PIXELS) {
        return EMPTY;
    }
    std::size_t copied = 0, scaled = 64;
    for (const Mip& m : texture.mips) {
        if (m.storedSize && caches.find(texture.cache).empty()) {
            continue;
        }
        if (m.longest() <= options.maxTexture) {
            copied += m.size + MIP_EXTRA;
        }
        else {
            int width = m.width, height = m.height;
            while (std::max(width, height) > options.maxTexture) {
                width = std::max(1, width / 2);
                height = std::max(1, height / 2);
            }
            const bool isSmall = std::min(width, height) < BLOCK_SIZE;
            scaled = std::max(scaled, imageSize(isSmall ? "PF_A8R8G8B8" : texture.format, width, height));
        }
    }
    return EMPTY + std::max(copied, scaled + MIP_EXTRA);
}

}

namespace {

std::size_t sizeOfName(const Name& name) {
    const bool isUtf16 = std::any_of(name.text.begin(), name.text.end(), [](char c) { return c & 0x80; });
    return 4 + (isUtf16 ? 2 : 1) * (name.text.size() + 1) + 8;
}

// Adds each object to what `contentOf` returns for it, unless that is null
void add(PartialPackage& file, const std::function<PackageContent*(const Object&)>& contentOf) {
    const Package& package = file.package();
    for (const Object& o : package.exports) {
        PackageContent* const content = contentOf(o);
        if (!content) {
            continue;
        }
        PackageContent& out = *content;
        out.rest += EXPORT_SIZE + OBJECT_EXTRA;
        if (o.className == "StaticMesh" || o.className == "SkeletalMesh") {
            PackageContent::MeshSize mesh;
            try {
                Reader r = file.reader(o);
                const SkippedProperties found = skipProperties(package, o, r);
                mesh.properties = r.pos() - o.offset + 2 * PROPERTY_SIZE;
                std::string ignored;
                Mesh source;
                if (o.className == "SkeletalMesh") {
                    SkeletalMesh skeletal = readSkeletalMesh(package, r, found.hasVertexColors, ignored, true);
                    mesh.bones = skeletal.bones.size();
                    mesh.materials = skeletal.materials.size();
                    mesh.drawnVertices = skeletal.drawnVertices;
                    source = std::move(skeletal.mesh);
                }
                else {
                    source = readMesh(package, r, ignored, true).mesh;
                }
                mesh.vertices = source.vertices.size();
                mesh.triangles = source.triangles.size();
                mesh.sections = source.sections.size();
                mesh.uvSets = source.uvSets;
                mesh.fullPrecision = source.fullPrecision;
                mesh.hasColors = source.hasColors;
            }
            catch (const PackageError&) {
                mesh.properties = o.size;    // At most a box is generated from it
            }
            out.meshes.push_back(mesh);
            continue;
        }
        if (isTexture(o.className)) {
            try {
                Reader r = file.reader(o);
                const SkippedProperties found = skipProperties(package, o, r);
                PackageContent::TextureSize texture { r.pos() - o.offset + 4 * PROPERTY_SIZE, found.format.empty() ? "PF_A8R8G8B8" : found.format,
                    found.cache, readMips(r) };
                for (Mip& m : texture.mips) {
                    m.storedSize = m.data.empty() ? m.storedSize : 0;
                    m.data = {};
                }
                out.textures.push_back(std::move(texture));
                continue;
            }
            catch (const PackageError&) {
            }    // only its name says that it is a texture
        }
        out.rest += sizeOf(file, o);
        if (o.className.starts_with("MaterialExpression")) {
            out.rest += PARAMETER_EXTRA;
        }
        else if (o.className.find("Material") != std::string::npos) {
            out.rest += MATERIAL_EXTRA;
        }
    }
}

}

PackageContent inspect(const std::filesystem::path& path) {
    PartialPackage file(path);
    const Package& package = file.package();
    PackageContent out;
    out.rest = HEADER_SIZE + REPORT_SIZE + IMPORT_SIZE * package.imports.size();
    for (const Name& name : package.names) {
        out.rest += sizeOfName(name);
    }
    std::set<std::string> classes;
    for (const Object& o : package.exports) {
        if (classes.insert(o.className).second) {
            out.rest += 2 * (o.className.size() + REPORT_CLASS_SIZE);
        }
    }
    add(file, [&](const Object& o) { return isAlwaysRemoved(package, o) ? nullptr : &out; });
    return out;
}

std::map<std::string, PackageContent> inspectSplit(const std::vector<std::filesystem::path>& paths, const std::string& title) {
    std::deque<PartialPackage> files;
    const PartialPackage* which = nullptr;
    for (const std::filesystem::path& path : paths) {
        const PartialPackage& file = files.emplace_back(path);
        if (lower(file.package().title) == lower(title)) {
            which = &file;
        }
    }
    if (!which) {
        throw PackageError("the package was not found");
    }
    // Each package has its own header, and names and imports for its objects
    std::map<std::string, PackageContent> out;
    for (const Object& o : which->package().exports) {
        if (isSplitOff(which->package(), o)) {
            out[groupTitle(which->package(), o)].rest = HEADER_SIZE + REPORT_SIZE;
        }
    }
    std::set<std::string> objects;
    for (PartialPackage& file : files) {
        const Package& package = file.package();
        add(file, [&](const Object& o) -> PackageContent* {
            const auto part = isSplitOff(package, o) ? out.find(groupTitle(package, o)) : out.end();
            if (part == out.end() || !objects.insert(keyOf(package, o)).second) {
                return nullptr;
            }
            part->second.rest += sizeOfName(o.name) + SPLIT_EXTRA;
            return &part->second;
            });
    }
    return out;
}

std::uint64_t estimateSize(const PackageContent& content, const Options& options, TextureCaches& caches) {
    std::uint64_t size = content.rest;
    for (const PackageContent::MeshSize& mesh : content.meshes) {
        size += mesh.properties + meshSize(mesh, options);
    }
    for (const PackageContent::TextureSize& texture : content.textures) {
        size += texture.properties + textureSize(texture, options, caches);
    }
    return size;
}

}
