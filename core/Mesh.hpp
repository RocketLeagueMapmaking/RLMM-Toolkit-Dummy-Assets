// Static meshes: boxes that stand in for the game's meshes, simplified versions, and writing them the way UDK does.
#pragma once

#include <array>

#include "Output.hpp"

namespace dummyassets {

struct Bounds {
    std::array<float, 3> origin {}, extent {};    // half the size
    float radius = 0;
};

using Triangle = std::array<std::uint16_t, 3>;    // clockwise seen from the front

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
    };
    struct Section {
        std::int32_t material = 0;    // a reference in the output, 0 for none
        std::int32_t collision = 1, oldCollision = 1, shadow = 1;
        std::size_t triangles = 0;    // those after the ones of the section before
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

// Leaves at most that many vertices, and at most twice as many triangles. Every section keeps at least one triangle. If
// there are too many sections for that, the result is empty.
Mesh simplify(const Mesh& mesh, std::size_t maxVertices);

// The native data of a StaticMesh. A mesh without sections is valid as well, but nothing is drawn. `body` is the
// reference to the simple collision
void writeMesh(Output::Export& e, const Bounds& bounds, const Mesh& mesh, std::int32_t body, View guid);

// At least as much as writeMesh() writes
std::size_t maxMeshSize(std::size_t vertices, std::size_t triangles, std::size_t sections, int uvSets, bool fullPrecision, bool hasColors);

}
