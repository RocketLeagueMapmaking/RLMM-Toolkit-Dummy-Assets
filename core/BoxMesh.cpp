#include "BoxMesh.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>

namespace dummyassets {

namespace {

using Vec = std::array<float, 3>;
using Uv = std::array<float, 2>;
using Triangle = std::array<std::uint16_t, 3>;

struct Vertex {
    Vec position, normal, tangent;
    Uv uv, light;
};
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<Triangle> triangles;
    std::vector<std::size_t> sectionEnds;    // counted in triangles
};

constexpr float FLAT = 1e-4f;    // sides thinner than this part of the longest one are left out
constexpr std::size_t MAX_LEAF_TRIANGLES = 5;
constexpr int UV_SETS = 2;    // the texture, and light maps

Mesh boxes(const Bounds& b, std::size_t slices) {
    const auto longest = static_cast<std::size_t>(std::max_element(b.extent.begin(), b.extent.end()) - b.extent.begin());
    const float flat = b.extent[longest] * FLAT;
    Mesh mesh;
    // Every side gets its own cell in the UVs for light maps, with some space around it
    const auto columns = static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<float>(6 * slices))));
    for (std::size_t s = 0; s < slices; ++s) {
        Vec center = b.origin, extent = b.extent;
        extent[longest] /= static_cast<float>(slices);
        center[longest] += extent[longest] * static_cast<float>(2 * static_cast<int>(s) + 1 - static_cast<int>(slices));
        for (std::size_t side = 0; side < 6; ++side) {
            const std::size_t n = side / 2, u = (n + 1) % 3, v = (n + 2) % 3;
            if (extent[u] < flat || extent[v] < flat) {
                continue;
            }
            const float sign = side % 2 ? -1.0f : 1.0f;
            const auto first = static_cast<std::uint16_t>(mesh.vertices.size());
            const std::size_t cell = 6 * s + side;
            for (int k = 0; k < 4; ++k) {
                const float a = k == 1 || k == 2 ? 1.0f : -1.0f, c = k >= 2 ? 1.0f : -1.0f;
                Vertex x { center, {}, {}, { (a + 1) / 2, (1 - c) / 2 }, {} };
                // so that tangent x V direction = normal on both sides
                x.normal[n] = sign;
                x.tangent[u] = sign;
                x.position[n] += sign * extent[n];
                x.position[u] += sign * a * extent[u];
                x.position[v] += c * extent[v];
                x.light = { (static_cast<float>(cell % columns) + 0.1f + 0.8f * x.uv[0]) / static_cast<float>(columns),
                    (static_cast<float>(cell / columns) + 0.1f + 0.8f * x.uv[1]) / static_cast<float>(columns) };
                mesh.vertices.push_back(x);
            }
            auto at = [first](int i) { return static_cast<std::uint16_t>(first + i); };
            mesh.triangles.push_back({ at(0), at(2), at(1) });    // clockwise seen from the front
            mesh.triangles.push_back({ at(0), at(3), at(2) });
        }
        mesh.sectionEnds.push_back(mesh.triangles.size());
    }
    return mesh;
}

// The compact kDOP tree. A complete binary tree that halves the triangles, the first half taking the odd one, until a
// leaf holds at most 5. Leaves are not stored. A node has one byte per side of its box: at most one child is inset there,
// 128 + q for the first and 127 - q for the second, by q / 127 of the box's size. A zeroed spare ends the array.
struct Tree {
    struct Box {
        std::array<double, 3> low, high;
    };
    const Mesh& mesh;
    std::vector<std::array<std::uint8_t, 6>> nodes;
    std::vector<std::size_t> order;

    explicit Tree(const Mesh& m) :
        mesh(m)
    {
        std::size_t leaves = 1;
        while (leaves * MAX_LEAF_TRIANGLES < m.triangles.size()) {
            leaves *= 2;
        }
        nodes.resize(leaves);
        std::vector<std::size_t> all(m.triangles.size());
        std::iota(all.begin(), all.end(), std::size_t(0));
        visit(0, all, around(all));
    }

    Box around(std::span<const std::size_t> ids) const {
        Box b { { 1e30, 1e30, 1e30 }, { -1e30, -1e30, -1e30 } };
        for (std::size_t t : ids) {
            for (std::uint16_t i : mesh.triangles[t]) {
                for (std::size_t k = 0; k < 3; ++k) {
                    b.low[k] = std::min<double>(b.low[k], mesh.vertices[i].position[k]);
                    b.high[k] = std::max<double>(b.high[k], mesh.vertices[i].position[k]);
                }
            }
        }
        return b;
    }

    void visit(std::size_t node, std::vector<std::size_t> ids, const Box& box) {
        if (node + 1 >= nodes.size()) {
            order.insert(order.end(), ids.begin(), ids.end());
            return;
        }
        auto middle = [&](std::size_t t, std::size_t k) {
            double sum = 0;
            for (std::uint16_t i : mesh.triangles[t]) {
                sum += mesh.vertices[i].position[k];
            }
            return sum;
        };
        std::size_t axis = 0;
        double widest = -1;
        for (std::size_t k = 0; k < 3; ++k) {
            const auto [low, high] =
                std::minmax_element(ids.begin(), ids.end(), [&](std::size_t a, std::size_t b) { return middle(a, k) < middle(b, k); });
            if (const double spread = middle(*high, k) - middle(*low, k); spread > widest) {
                widest = spread;
                axis = k;
            }
        }
        std::stable_sort(ids.begin(), ids.end(), [&](std::size_t a, std::size_t b) { return middle(a, axis) < middle(b, axis); });
        const auto half = ids.begin() + static_cast<std::ptrdiff_t>((ids.size() + 1) / 2);
        const std::vector<std::size_t> halves[2] = { { ids.begin(), half }, { half, ids.end() } };
        const Box exact[2] = { around(halves[0]), around(halves[1]) };
        Box children[2] = { box, box };
        for (std::size_t k = 0; k < 3; ++k) {
            const double size = box.high[k] - box.low[k];
            for (std::size_t top = 0; top < 2; ++top) {
                std::uint8_t& out = nodes[node][3 * top + k];
                if (size <= 0) {
                    out = 1;
                    continue;
                }    // flat: any inset is zero
                double insets[2];
                for (std::size_t c = 0; c < 2; ++c) {
                    insets[c] = top ? box.high[k] - exact[c].high[k] : exact[c].low[k] - box.low[k];
                }
                const std::size_t child = insets[0] >= insets[1] ? 0 : 1;
                const int q =
                    std::clamp(static_cast<int>(insets[child] / size * 127) - 1, 0, 126);    // rounded down, so boxes are slightly too big
                out = static_cast<std::uint8_t>(child ? 127 - q : 128 + q);
                (top ? children[child].high : children[child].low)[k] += (top ? -1 : 1) * size * q / 127;
            }
        }
        for (std::size_t c = 0; c < 2; ++c) {
            visit(2 * node + 1 + c, halves[c], children[c]);
        }
    }
};

float distance(const Vec& a, const Vec& b) {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

// World units per unit of UV, the way UDK picks it: the lower quartile over all triangles
float streamingFactor(const Mesh& m, Uv Vertex::* uv) {
    std::vector<float> ratios;
    for (const Triangle& t : m.triangles) {
        const Vertex &a = m.vertices[t[0]], &b = m.vertices[t[1]], &c = m.vertices[t[2]];
        auto ratio = [&](const Vertex& x) {
            return distance(a.position, x.position) / std::hypot((a.*uv)[0] - (x.*uv)[0], (a.*uv)[1] - (x.*uv)[1]);
        };
        ratios.push_back(std::max(ratio(b), ratio(c)));
    }
    std::sort(ratios.rbegin(), ratios.rend());
    return ratios.empty() ? 0 : ratios[ratios.size() * 3 / 4];
}

std::uint16_t half(float f) {    // only for 0 to 1
    if (f < 1.0f / 16384) {
        return 0;
    }
    int exponent;
    const float mantissa = std::frexp(f, &exponent);
    const int bits = static_cast<int>(std::lround((mantissa * 2 - 1) * 1024));
    return static_cast<std::uint16_t>(((exponent + 14) << 10) + bits);
}

void putNormal(Writer& w, const Vec& n, std::uint8_t last) {
    for (float c : n) {
        w.put(static_cast<std::uint8_t>(std::clamp(c * 127.5f + 127.5f, 0.0f, 255.0f)));
    }
    w.put(last);
}

template <class T>
void putVec(Writer& w, const T& v) {
    for (float c : v) {
        w.put(c);
    }
}

void putIndices(Writer& w, const std::vector<std::uint16_t>& indices) {
    w.put(std::int32_t(2), static_cast<std::int32_t>(indices.size()));
    for (std::uint16_t i : indices) {
        w.put(i);
    }
}

}

void writeBoxMesh(Output::Export& e, const Bounds& wanted, const std::vector<std::int32_t>& materials, View guid) {
    Bounds b = wanted;
    for (float& x : b.extent) {
        x = std::isfinite(x) ? std::abs(x) : 0;
    }
    for (float& x : b.origin) {
        if (!std::isfinite(x)) {
            x = 0;
        }
    }
    const float longest = std::max(*std::max_element(b.extent.begin(), b.extent.end()), 0.01f);
    if (std::count_if(b.extent.begin(), b.extent.end(), [&](float x) { return x >= longest * FLAT; }) < 2) {
        for (float& x : b.extent) {
            x = std::max(x, longest / 100);    // a line or a point: nothing would be left of it
        }
    }
    b.radius = std::hypot(b.extent[0], b.extent[1], b.extent[2]);

    const Mesh mesh = boxes(b, materials.size());
    const Tree tree(mesh);
    const auto vertices = static_cast<std::int32_t>(mesh.vertices.size()), triangles = static_cast<std::int32_t>(mesh.triangles.size());
    std::vector<std::int32_t> sectionOf;
    for (std::size_t s = 0; s < mesh.sectionEnds.size(); ++s) {
        sectionOf.resize(mesh.sectionEnds[s], static_cast<std::int32_t>(s));
    }

    Writer& w = e.body;
    putVec(w, b.origin);
    putVec(w, b.extent);
    w.put(b.radius);
    w.putAs<std::int32_t>(0);    // no simple collision
    const Tree::Box box = tree.around(tree.order);
    for (double c : box.low) {
        w.put(static_cast<float>(c));
    }
    for (double c : box.high) {
        w.put(static_cast<float>(c));
    }
    w.putAs<std::int32_t>(6, static_cast<std::int32_t>(tree.nodes.size()));
    for (const auto& node : tree.nodes) {
        w.raw(node);
    }
    w.putAs<std::int32_t>(8, triangles);
    for (std::size_t t : tree.order) {
        for (std::uint16_t i : mesh.triangles[t]) {
            w.put(i);
        }
        w.put(static_cast<std::uint16_t>(sectionOf[t]));
    }
    w.putAs<std::int32_t>(18, 0, 0, 0, 0, 1);    // version, unused, one level of detail

    Writer raw;    // the source that UDK rebuilds the mesh from
    for (std::size_t t = 0; t < mesh.triangles.size(); ++t) {
        const Triangle& corners = mesh.triangles[t];
        for (std::uint16_t i : corners) {
            putVec(raw, mesh.vertices[i].position);
        }
        for (std::uint16_t i : corners) {
            putVec(raw, mesh.vertices[i].uv);
            putVec(raw, mesh.vertices[i].light);
            raw.zeros(6 * 8);
        }
        for (int i = 0; i < 3; ++i) {
            raw.put(~std::uint32_t(0));    // white
        }
        raw.putAs<std::int32_t>(sectionOf[t], 0, 0, UV_SETS);    // material, fragment, smoothing, UV sets
        raw.zeros(2 * 36);    // tangents: worked out by UDK
        for (std::uint16_t i : corners) {
            putVec(raw, mesh.vertices[i].normal);
        }
        raw.putAs<std::int32_t>(0, 1);    // the normals are explicit
    }
    w.putAs<std::int32_t>(0, triangles, static_cast<std::int32_t>(raw.size()));
    e.bulk.push_back(w.size());
    w.putAs<std::int32_t>(0);
    w.raw(raw.bytes);

    w.put(static_cast<std::int32_t>(materials.size()));
    std::size_t first = 0;
    for (std::size_t s = 0; s < materials.size(); ++s) {
        const auto start = static_cast<std::int32_t>(3 * first), count = static_cast<std::int32_t>(mesh.sectionEnds[s] - first);
        const std::int32_t low = 2 * static_cast<std::int32_t>(first),
                           high = 2 * static_cast<std::int32_t>(mesh.sectionEnds[s]) - 1;    // 4 vertices per 2 triangles
        w.putAs<std::int32_t>(materials[s], 1, 1, 1, start, count, low, high, static_cast<std::int32_t>(s));
        w.putAs<std::int32_t>(1, start, count);    // one fragment: all of it
        w.putAs<std::uint8_t>(0);
        first = mesh.sectionEnds[s];
    }

    w.putAs<std::int32_t>(12, vertices, 12, vertices);
    for (const Vertex& v : mesh.vertices) {
        putVec(w, v.position);
    }
    constexpr std::int32_t STRIDE = 8 + 4 * UV_SETS;
    w.putAs<std::int32_t>(UV_SETS, STRIDE, vertices, 0, STRIDE, vertices);
    for (const Vertex& v : mesh.vertices) {
        // V runs against normal x tangent
        putNormal(w, v.tangent, 128);
        putNormal(w, v.normal, 0);
        w.put(half(v.uv[0]), half(v.uv[1]), half(v.light[0]), half(v.light[1]));
    }
    w.putAs<std::int32_t>(0, 0, vertices);    // no vertex colors

    std::vector<std::uint16_t> indices, wires, adjacency;
    std::set<std::pair<std::uint16_t, std::uint16_t>> edges;
    for (const Triangle& t : mesh.triangles) {
        indices.insert(indices.end(), t.begin(), t.end());
        for (std::size_t k = 0; k < 3; ++k) {
            edges.insert(std::minmax(t[k], t[(k + 1) % 3]));
        }
        for (std::size_t k : { 0, 1, 2, 0, 1, 1, 2, 2, 0, 0, 1, 2 }) {
            adjacency.push_back(t[k]);
        }
    }
    for (const auto& [a, c] : edges) {
        wires.push_back(a);
        wires.push_back(c);
    }
    putIndices(w, indices);
    putIndices(w, wires);
    putIndices(w, adjacency);

    w.putAs<std::int32_t>(1);    // settings per level of detail
    w.zeros(24);    // thumbnail angle and distance, high-res source
    w.raw(guid);
    w.putAs<std::int32_t>(3, 4);    // vertex position version, streaming factors
    w.put(streamingFactor(mesh, &Vertex::uv), streamingFactor(mesh, &Vertex::light), 0.0f, 0.0f);
    w.putAs<std::int32_t>(1, 0, 0);
}

}
