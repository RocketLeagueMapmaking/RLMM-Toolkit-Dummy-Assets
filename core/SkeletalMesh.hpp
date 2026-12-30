// Skeletal meshes: a mesh with bones, and writing it the way UDK does.
#pragma once

#include "Mesh.hpp"
#include "Package.hpp"

namespace dummyassets {

struct Bone {
    Name name;
    std::uint32_t flags = 0;
    std::array<float, 7> pose {};    // rotation and position, relative to the parent
    std::int32_t children = 0, parent = 0;
    std::uint32_t color = ~0u;
};

struct SkeletalMesh {
    Bounds bounds;
    std::vector<std::int32_t> materials;    // references. The material of a section is a position in this list
    std::array<float, 3> origin {};
    std::array<std::int32_t, 3> rotation {};
    std::vector<Bone> bones;
    std::int32_t depth = 0;    // of the hierarchy
    Bytes requiredBones;    // positions in the list
    Mesh mesh;    // the first level of detail
    std::size_t drawnVertices = 0;    // at most, if those of more than one section count more than once
};

// A box around the geometry, not around the bounds: those are about twice as big, so that there is space for animations. It
// follows the root bone. It has one slice per section, or one per material if there are no sections
Mesh skeletalBox(const SkeletalMesh& source);

// The native data of a SkeletalMesh with one level of detail. A mesh without sections is valid as well, but nothing is
// drawn. The materials have to be references in the output. `clothing` is the length of the property ClothingAssets
void writeSkeletalMesh(Output& output, Output::Export& e, const SkeletalMesh& source, const Mesh& mesh, std::int32_t clothing);

// At least as much as writeSkeletalMesh() writes. `bones` are those of the skeleton
std::size_t maxSkeletalMeshSize(std::size_t vertices, std::size_t triangles, std::size_t sections, std::size_t bones, std::size_t materials,
    int uvSets, bool fullPrecision, bool hasColors);

}
