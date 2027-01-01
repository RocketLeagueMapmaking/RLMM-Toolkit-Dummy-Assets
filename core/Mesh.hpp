// Meshes: boxes that stand in for the game's meshes, simplified versions, and writing static meshes the way UDK does.
#pragma once

#include <array>

#include "Output.hpp"

namespace dummyassets {

struct Bounds {
    std::array<float, 3> origin {}, extent {};    // half the size
    float radius = 0;
};

using Triangle = std::array<std::uint32_t, 3>;    // clockwise seen from the front

struct Mesh {
    static constexpr int MAX_UV_SETS = 4;

    using Vec = std::array<float, 3>;
    using Uv = std::array<float, 2>;
    using Packed = std::array<std::uint8_t, 4>;    // -1 to 1 as 0 to 255. The last one of the normal is the sign of the V direction

    struct Vertex {
        Vec position {};
        Packed tangent {}, normal {};
        std::array<Uv, MAX_UV_SETS> uv {};
        std::uint32_t color = ~0u;
        std::array<std::uint8_t, 4> bones {}, weights {};    // of a skeletal mesh. The weights add up to 255
    };
    struct Section {
        std::int32_t material = 0;    // a reference in the output, 0 for none
        std::int32_t collision = 1, oldCollision = 1, shadow = 1;
        std::size_t triangles = 0;    // those after the ones of the section before
        std::vector<std::uint16_t> bones;    // of a skeletal mesh: what the bones of the vertices refer to
    };

    std::vector<Vertex> vertices;
    std::vector<Triangle> triangles;
    std::vector<Section> sections;
    int uvSets = 1;
    bool fullPrecision = false;    // UVs of 32 instead of 16 bits
    bool hasColors = false;
};

// A box that fills the bounds, cut into one slice per material so that every material slot exists and can be seen.
// The bounds are changed to those of the box if they are too thin for one
Mesh boxMesh(Bounds& bounds, const std::vector<std::int32_t>& materials);

// Nothing to see, but every material slot exists: one triangle without an area for each, in the middle of the bounds.
// UDK has not been tested with sections that have no triangle at all
Mesh invisibleMesh(const Bounds& bounds, const std::vector<std::int32_t>& materials);

// Leaves at most that many vertices, and at most twice as many triangles. Every section keeps at least one triangle. If
// there are too many sections for that, the result is empty.
Mesh simplify(const Mesh& mesh, std::size_t maxVertices);

// UDK has 16 bits for the vertices of a triangle in a static mesh. The game can have more
constexpr std::size_t MAX_STATIC_VERTICES = 65535;

// World units per unit of UV, as UDK stores it for the streaming of textures
float streamingFactor(const Mesh& mesh, std::size_t uvSet);

std::uint16_t toHalf(float value);

// The native data of a StaticMesh, with at most MAX_STATIC_VERTICES. A mesh without sections is valid as well, but nothing is drawn. `body` is the
// reference to the simple collision
void writeMesh(Output::Export& e, const Bounds& bounds, const Mesh& mesh, std::int32_t body, View guid);

// At least as much as writeMesh() writes
std::size_t maxMeshSize(std::size_t vertices, std::size_t triangles, std::size_t sections, int uvSets, bool fullPrecision, bool hasColors);

}
