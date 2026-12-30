// Reads the data of meshes and textures that follows their properties.
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "Mesh.hpp"
#include "Package.hpp"
#include "SkeletalMesh.hpp"

namespace dummyassets {

// The .tfc files in which the game stores the larger versions of its textures
class TextureCaches {
public:
    // The first folder that has a file counts
    explicit TextureCaches(std::vector<std::filesystem::path> folders = {}) :
        mFolders(std::move(folders)) {}

    // An empty path if there is no such file. The name is the one in a texture's properties
    const std::filesystem::path& find(const std::string& name);

    // `size` is that of the decompressed data
    Bytes read(const std::string& name, std::int64_t offset, std::size_t storedSize, std::size_t size);

private:
    std::vector<std::filesystem::path> mFolders;
    std::map<std::string, std::filesystem::path> mFound;
};

struct Mip {
    int width = 0, height = 0;
    View data;    // empty if it is in a cache
    std::int64_t offset = 0;    // in the cache
    std::size_t storedSize = 0, size = 0;

    int longest() const { return width > height ? width : height; }
};

// From the largest to the smallest one. Leaves out those that the game does not have. `r` is behind the properties
std::vector<Mip> readMips(Reader r);

// Whether something can be the material of a mesh. None can, too
bool isMaterial(const Object* o);

struct MeshSource {
    Bounds bounds;
    std::int32_t body = 0;    // the simple collision
    Mesh mesh;    // the first level of detail. The materials are references in the package that was read
};

// Throws a PackageError if the bounds cannot be read. If only the rest cannot, `problem` says why, and there are no
// vertices or not even sections. With `onlySizes`, vertices and triangles are counted but have no content
MeshSource readMesh(const Package& package, Reader r, std::string& problem, bool onlySizes = false);

// The same for a skeletal mesh. Without its skeleton, there is nothing to replace it with, so that is a PackageError as
// well. `hasColors` is one of its properties
SkeletalMesh readSkeletalMesh(const Package& package, Reader r, bool hasColors, std::string& problem, bool onlySizes = false);

}
