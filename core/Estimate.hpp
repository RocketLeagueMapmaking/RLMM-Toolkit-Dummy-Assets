// How large the dummy assets of a package get at most, without generating them.
#pragma once

#include <map>

#include "Assets.hpp"
#include "Converter.hpp"

namespace dummyassets {

// Everything about a package that decides over the size, for any quality
struct PackageContent {
    struct MeshSize {
        std::size_t properties = 0, vertices = 0, triangles = 0, sections = 0;
        int uvSets = 1;
        bool fullPrecision = false, hasColors = false;
        std::size_t bones = 0, materials = 0, drawnVertices = 0;    // only of skeletal meshes
    };
    struct TextureSize {
        std::size_t properties = 0;
        std::string format, cache;
        std::vector<Mip> mips;    // without data. Those with a stored size of 0 are in the package
    };
    std::size_t rest = 0;    // what is the same for each quality
    std::vector<MeshSize> meshes;
    std::vector<TextureSize> textures;
};

// Much faster than loading the package, because most of it is skipped. Throws a PackageError if it cannot be read
PackageContent inspect(const std::filesystem::path& package);

// The same for each package from a combined one, by title in lower case. `packages` are those that are searched for them, see
// Generator::split()
std::map<std::string, PackageContent> inspectSplit(const std::vector<std::filesystem::path>& packages, const std::string& title);

// Never too low, including what the package adds to the report. `caches` are those of the options
std::uint64_t estimateSize(const PackageContent& content, const Options& options, TextureCaches& caches);

}
