// Boxes that stand in for the game's meshes.
#pragma once

#include <array>

#include "Output.hpp"

namespace dummyassets {

struct Bounds {
    std::array<float, 3> origin {}, extent {};    // half the size
    float radius = 0;
};

// The native data of a StaticMesh: a box that fills the bounds, cut into one slice per material so that every material
// slot exists and can be seen. `materials` are references in the output, 0 for none.
void writeBoxMesh(Output::Export& e, const Bounds& bounds, const std::vector<std::int32_t>& materials, View guid);

}
