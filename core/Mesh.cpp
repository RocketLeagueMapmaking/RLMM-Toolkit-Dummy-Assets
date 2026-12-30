#include "Mesh.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <map>
#include <numeric>
#include <set>

#include <meshoptimizer.h>

namespace dummyassets {

namespace {

using Vec = Mesh::Vec;
using Uv = Mesh::Uv;
using Packed = Mesh::Packed;
using Vertex = Mesh::Vertex;

constexpr float FLAT = 1e-4f;    // sides thinner than this part of the longest one are left out
constexpr std::size_t MAX_LEAF_TRIANGLES = 5;

Packed pack(const Vec& v, std::uint8_t last) {
    Packed out { 0, 0, 0, last };
    for (std::size_t k = 0; k < 3; ++k) {
        out[k] = static_cast<std::uint8_t>(std::clamp(v[k] * 127.5f + 127.5f, 0.0f, 255.0f));
    }
    return out;
}

Vec unpack(const Packed& p) {
    Vec out {};
    for (std::size_t k = 0; k < 3; ++k) {
        out[k] = p[k] == 127 || p[k] == 128 ? 0 : static_cast<float>(p[k]) / 127.5f - 1;    // there is no byte for exactly 0
    }
    return out;
}

Mesh boxes(const Bounds& b, const std::vector<std::int32_t>& materials) {
    const std::size_t slices = materials.size();
    const auto longest = static_cast<std::size_t>(std::max_element(b.extent.begin(), b.extent.end()) - b.extent.begin());
    const float flat = b.extent[longest] * FLAT;
    Mesh mesh;
    mesh.uvSets = 2;    // the texture, and light maps
    // Every side gets its own cell in the UVs for light maps, with some space around it
    const auto columns = static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<float>(6 * slices))));
    for (std::size_t s = 0; s < slices; ++s) {
        Mesh::Section& section = mesh.sections.emplace_back();
        section.material = materials[s];
        Vec center = b.origin, extent = b.extent;
        extent[longest] /= static_cast<float>(slices);
        center[longest] += extent[longest] * static_cast<float>(2 * static_cast<int>(s) + 1 - static_cast<int>(slices));
        for (std::size_t side = 0; side < 6; ++side) {
            const std::size_t n = side / 2, u = (n + 1) % 3, v = (n + 2) % 3;
            if (extent[u] < flat || extent[v] < flat) {
                continue;
            }
            const float sign = side % 2 ? -1.0f : 1.0f;
            const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
            const std::size_t cell = 6 * s + side;
            for (int k = 0; k < 4; ++k) {
                const float a = k == 1 || k == 2 ? 1.0f : -1.0f, c = k >= 2 ? 1.0f : -1.0f;
                Vertex x;
                x.position = center;
                x.uv[0] = { (a + 1) / 2, (1 - c) / 2 };
                // so that tangent x V direction = normal on both sides. V runs against normal x tangent
                Vec normal {}, tangent {};
                normal[n] = sign;
                tangent[u] = sign;
                x.normal = pack(normal, 0);
                x.tangent = pack(tangent, 128);
                x.position[n] += sign * extent[n];
                x.position[u] += sign * a * extent[u];
                x.position[v] += c * extent[v];
                x.uv[1] = { (static_cast<float>(cell % columns) + 0.1f + 0.8f * x.uv[0][0]) / static_cast<float>(columns),
                    (static_cast<float>(cell / columns) + 0.1f + 0.8f * x.uv[0][1]) / static_cast<float>(columns) };
                mesh.vertices.push_back(x);
            }
            auto at = [first](std::uint32_t i) { return first + i; };
            mesh.triangles.push_back({ at(0), at(2), at(1) });    // clockwise seen from the front
            mesh.triangles.push_back({ at(0), at(3), at(2) });
            section.triangles += 2;
        }
    }
    return mesh;
}

// The compact kDOP tree. A complete binary tree that halves the triangles, the first half taking the odd one, until a
// leaf holds at most 5. Leaves are not stored. A node has one byte per side of its box: at most one child is inset there,
// 128 + q for the first and 127 - q for the second, by q / 127 of the box's size. A zeroed spare ends the array.
// Only triangles of sections with collision are in it. Without any, there are no nodes either.
struct Tree {
    struct Box {
        std::array<double, 3> low, high;
    };
    const Mesh& mesh;
    std::vector<std::array<std::uint8_t, 6>> nodes;
    std::vector<std::size_t> order;
    Box box { {}, {} };

    explicit Tree(const Mesh& m) :
        mesh(m)
    {
        std::vector<std::size_t> all;
        std::size_t first = 0;
        for (const Mesh::Section& s : m.sections) {
            for (std::size_t t = first; s.collision && t < first + s.triangles; ++t) {
                all.push_back(t);
            }
            first += s.triangles;
        }
        if (all.empty()) {
            return;
        }
        std::size_t leaves = 1;
        while (leaves * MAX_LEAF_TRIANGLES < all.size()) {
            leaves *= 2;
        }
        nodes.resize(leaves);
        box = around(all);
        visit(0, all, box);
    }

    Box around(std::span<const std::size_t> ids) const {
        Box b { { 1e30, 1e30, 1e30 }, { -1e30, -1e30, -1e30 } };
        for (std::size_t t : ids) {
            for (std::uint32_t i : mesh.triangles[t]) {
                for (std::size_t k = 0; k < 3; ++k) {
                    b.low[k] = std::min<double>(b.low[k], mesh.vertices[i].position[k]);
                    b.high[k] = std::max<double>(b.high[k], mesh.vertices[i].position[k]);
                }
            }
        }
        return b;
    }

    void visit(std::size_t node, std::vector<std::size_t> ids, const Box& outside) {
        if (node + 1 >= nodes.size()) {
            order.insert(order.end(), ids.begin(), ids.end());
            return;
        }
        auto middle = [&](std::size_t t, std::size_t k) {
            double sum = 0;
            for (std::uint32_t i : mesh.triangles[t]) {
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
        Box children[2] = { outside, outside };
        for (std::size_t k = 0; k < 3; ++k) {
            const double size = outside.high[k] - outside.low[k];
            for (std::size_t top = 0; top < 2; ++top) {
                std::uint8_t& out = nodes[node][3 * top + k];
                if (size <= 0) {
                    out = 1;
                    continue;
                }    // flat: any inset is zero
                double insets[2];
                for (std::size_t c = 0; c < 2; ++c) {
                    insets[c] = top ? outside.high[k] - exact[c].high[k] : exact[c].low[k] - outside.low[k];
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

template <class T>
void putVec(Writer& w, const T& v) {
    for (float c : v) {
        w.put(c);
    }
}

void putIndices(Writer& w, const std::vector<std::uint32_t>& indices) {
    w.put(std::int32_t(2), static_cast<std::int32_t>(indices.size()));
    for (std::uint32_t i : indices) {
        w.put(static_cast<std::uint16_t>(i));
    }
}

float areaOf(const std::vector<Vertex>& vertices, const std::uint32_t* corners) {
    const Vec &a = vertices[corners[0]].position, &b = vertices[corners[1]].position, &c = vertices[corners[2]].position;
    const Vec u { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, v { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
    return std::hypot(u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]) / 2;
}

// The bones of a vertex are positions in the list of its section
void translateBones(Vertex& v, const std::vector<std::uint16_t>& from, std::vector<std::uint16_t>& to) {
    constexpr std::size_t MAX_BONES = 75;    // that UDK can draw at once
    for (std::size_t k = 0; k < 4 && !from.empty(); ++k) {
        const std::uint16_t bone = v.weights[k] ? from.at(v.bones[k]) : to.at(0);
        auto it = std::find(to.begin(), to.end(), bone);
        if (it == to.end()) {
            it = to.size() < MAX_BONES ? to.insert(to.end(), bone) : to.begin();
        }
        v.bones[k] = static_cast<std::uint8_t>(it - to.begin());
    }
}

// Points all over the surface, more or less evenly
std::vector<Vec> samples(const std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& indices, std::size_t count) {
    double total = 0;
    for (std::size_t i = 0; i < indices.size(); i += 3) {
        total += areaOf(vertices, &indices[i]);
    }
    std::vector<Vec> out;
    double due = 0.5;
    std::uint32_t k = 0;
    for (std::size_t i = 0; i < indices.size() && total > 0; i += 3) {
        for (due += areaOf(vertices, &indices[i]) / total * static_cast<double>(count); due >= 1; due--) {
            // The R2 sequence, folded into the triangle
            ++k;
            float a = static_cast<float>(std::fmod(k * 0.7548776662466927, 1.0)), b = static_cast<float>(std::fmod(k * 0.5698402909980532, 1.0));
            if (a + b > 1) {
                a = 1 - a;
                b = 1 - b;
            }
            Vec p {};
            for (std::size_t c = 0; c < 3; ++c) {
                p[c] = (1 - a - b) * vertices[indices[i]].position[c] + a * vertices[indices[i + 1]].position[c]
                    + b * vertices[indices[i + 2]].position[c];
            }
            out.push_back(p);
        }
    }
    return out;
}

// How far the original surface is from the simplified one on average. High if whole parts are missing
double coverageError(const std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& original, const std::vector<std::uint32_t>& simplified) {
    const std::vector<Vec> wanted = samples(vertices, original, 500), there = samples(vertices, simplified, 2000);
    if (there.empty()) {
        return DBL_MAX;
    }
    double sum = 0;
    for (const Vec& p : wanted) {
        float nearest = FLT_MAX;
        for (const Vec& q : there) {
            nearest = std::min(nearest, distance(p, q));
        }
        sum += nearest;
    }
    return sum;
}

// The simplifier can only be asked for a number of triangles, so it takes some steps to get to the number of vertices.
// Works best for connected surfaces. Of many loose parts, only a few would be left.
template <class Fits>
std::vector<std::uint32_t> collapse(const std::vector<Vertex>& vertices, std::vector<std::uint32_t> indices,
    const std::vector<std::size_t>& sectionOf, std::size_t maxVertices, Fits fits) {
    // Vertices may be merged where normals or UVs differ, but not where materials do
    std::map<Vec, std::size_t> sectionAt;
    std::set<Vec> borders;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        if (sectionAt.emplace(vertices[i].position, sectionOf[i]).first->second != sectionOf[i]) {
            borders.insert(vertices[i].position);
        }
    }
    std::vector<unsigned char> flags;
    for (const Vertex& v : vertices) {
        flags.push_back(borders.contains(v.position) ? meshopt_SimplifyVertex_Protect : 0);
    }

    std::vector<float> attributes;
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const Vec n = unpack(vertices[i].normal);
        attributes.insert(attributes.end(), { n[0], n[1], n[2], static_cast<float>(sectionOf[i]) });
    }
    constexpr float WEIGHTS[4] = { 0.5f, 0.5f, 0.5f, 4.0f };
    for (std::size_t target = std::min(indices.size() / 3, 2 * maxVertices); target && !fits(indices); target = target * 7 / 8) {
        if (indices.size() / 3 <= target) {
            continue;
        }
        std::vector<std::uint32_t> next(indices.size());
        next.resize(meshopt_simplifyWithAttributes(next.data(), indices.data(), indices.size(), vertices[0].position.data(), vertices.size(),
            sizeof(Vertex), attributes.data(), 4 * sizeof(float), WEIGHTS, 4, flags.data(), target * 3, FLT_MAX,
            meshopt_SimplifyPermissive | meshopt_SimplifyPrune, nullptr));
        if (next.size() == indices.size()) {
            break;    // asking for less does not help
        }
        indices = std::move(next);
    }
    return fits(indices) ? indices : std::vector<std::uint32_t>();
}

// Merges vertices that are close to each other, connected or not. The result covers everything, but less precisely.
template <class Fits>
std::vector<std::uint32_t> cluster(const std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& indices,
    const std::vector<std::size_t>& sectionOf, std::size_t sectionCount, std::size_t maxVertices, Fits fits) {
    std::vector<std::vector<std::uint32_t>> sections(sectionCount);
    for (std::uint32_t i : indices) {
        sections[sectionOf[i]].push_back(i);
    }
    for (double part = std::min(1.0, 6.0 * static_cast<double>(maxVertices) / static_cast<double>(indices.size())); part > 0.001; part *= 0.93) {
        std::vector<std::uint32_t> out;
        for (const std::vector<std::uint32_t>& section : sections) {
            if (section.empty()) {
                continue;
            }
            const auto target = std::max<std::size_t>(1, static_cast<std::size_t>(part * static_cast<double>(section.size() / 3)));
            std::vector<std::uint32_t> next(section.size());
            next.resize(meshopt_simplifySloppy(next.data(), section.data(), section.size(), vertices[0].position.data(), vertices.size(),
                sizeof(Vertex), nullptr, 3 * target, FLT_MAX, nullptr));
            out.insert(out.end(), next.begin(), next.end());
        }
        if (out.empty() || fits(out)) {
            return out;
        }
    }
    return {};
}

}

// World units per unit of UV, the way UDK picks it: the lower quartile over all triangles
float streamingFactor(const Mesh& m, std::size_t uv) {
    std::vector<float> ratios;
    for (const Triangle& t : m.triangles) {
        const Vertex &a = m.vertices[t[0]], &b = m.vertices[t[1]], &c = m.vertices[t[2]];
        auto ratio = [&](const Vertex& x) {
            return distance(a.position, x.position) / std::hypot(a.uv[uv][0] - x.uv[uv][0], a.uv[uv][1] - x.uv[uv][1]);
        };
        if (const float r = std::max(ratio(b), ratio(c)); std::isfinite(r)) {    // not without an area in the texture
            ratios.push_back(r);
        }
    }
    std::sort(ratios.rbegin(), ratios.rend());
    return ratios.empty() ? 0 : ratios[ratios.size() * 3 / 4];
}

std::uint16_t toHalf(float f) {
    const auto sign = static_cast<std::uint16_t>(std::signbit(f) ? 0x8000 : 0);
    f = std::abs(f);
    if (!(f < 65504)) {
        return sign | 0x7BFF;    // the largest one
    }
    if (f < 1.0f / 16384) {
        return sign | static_cast<std::uint16_t>(std::lround(f * 16777216));    // has no exponent
    }
    int exponent;
    const float mantissa = std::frexp(f, &exponent);
    const int bits = static_cast<int>(std::lround((mantissa * 2 - 1) * 1024));
    return sign | static_cast<std::uint16_t>(((exponent + 14) << 10) + bits);
}

Mesh boxMesh(Bounds& b, const std::vector<std::int32_t>& materials) {
    const float longest = std::max(*std::max_element(b.extent.begin(), b.extent.end()), 0.01f);
    if (std::count_if(b.extent.begin(), b.extent.end(), [&](float x) { return x >= longest * FLAT; }) < 2) {
        for (float& x : b.extent) {
            x = std::max(x, longest / 100);    // a line or a point: nothing would be left of it
        }
    }
    b.radius = std::hypot(b.extent[0], b.extent[1], b.extent[2]);
    return boxes(b, materials);
}

Mesh invisibleMesh(const Bounds& b, const std::vector<std::int32_t>& materials) {
    Mesh mesh;
    mesh.uvSets = 2;    // as in a box, for the light map
    for (const std::int32_t material : materials) {
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        Mesh::Vertex v;
        v.position = b.origin;
        v.tangent = { 255, 128, 128, 128 };
        v.normal = { 128, 128, 255, 255 };
        mesh.vertices.insert(mesh.vertices.end(), 3, v);
        mesh.triangles.push_back({ first, first + 1, first + 2 });
        Mesh::Section& s = mesh.sections.emplace_back();
        s.material = material;
        s.collision = s.oldCollision = 0;
        s.triangles = 1;
    }
    return mesh;
}

Mesh simplify(const Mesh& mesh, std::size_t maxVertices) {
    if (mesh.vertices.size() <= maxVertices && mesh.triangles.size() <= 2 * maxVertices) {
        return mesh;
    }
    if (3 * mesh.sections.size() > maxVertices) {
        return {};
    }

    // No vertex is shared between sections. Then the simplifier sees a seam there, and moves both sides together, so that
    // no gaps open up
    std::vector<Vertex> vertices;
    std::vector<std::size_t> sectionOf;
    std::vector<std::uint32_t> indices;
    std::size_t first = 0;
    for (std::size_t s = 0; s < mesh.sections.size(); ++s) {
        std::vector<std::uint32_t> copies(mesh.vertices.size(), ~0u);
        for (std::size_t t = first; t < first + mesh.sections[s].triangles; ++t) {
            for (std::uint32_t i : mesh.triangles[t]) {
                if (copies[i] == ~0u) {
                    copies[i] = static_cast<std::uint32_t>(vertices.size());
                    vertices.push_back(mesh.vertices[i]);
                    sectionOf.push_back(s);
                }
                indices.push_back(copies[i]);
            }
        }
        first += mesh.sections[s].triangles;
    }

    const std::vector<std::uint32_t> original = indices;
    // In rare cases, the simplifier still connects a triangle to a vertex of another section, which has to be copied then
    const auto sectionOfTriangle = [&](const std::uint32_t* corners) {
        const std::size_t a = sectionOf[corners[0]], b = sectionOf[corners[1]], c = sectionOf[corners[2]];
        return b == c ? b : a;
    };
    const auto fits = [&](const std::vector<std::uint32_t>& list) {
        std::set<std::size_t> filled;
        std::set<std::pair<std::size_t, std::uint32_t>> used;
        for (std::size_t i = 0; i < list.size(); i += 3) {
            const std::size_t section = sectionOfTriangle(&list[i]);
            filled.insert(section);
            for (std::size_t k = 0; k < 3; ++k) {
                used.emplace(section, list[i + k]);
            }
        }
        const std::size_t missing = mesh.sections.size() - filled.size();
        return used.size() + 3 * missing <= maxVertices && list.size() / 3 + missing <= 2 * maxVertices;
    };
    indices = collapse(vertices, original, sectionOf, maxVertices, fits);
    if (const auto merged = cluster(vertices, original, sectionOf, mesh.sections.size(), maxVertices, fits);
        !merged.empty() && 2 * coverageError(vertices, original, merged) < coverageError(vertices, original, indices)) {
        indices = merged;
    }

    // Nothing may be left of a small section
    Mesh out;
    out.uvSets = mesh.uvSets;
    out.fullPrecision = mesh.fullPrecision;
    out.hasColors = mesh.hasColors;
    for (std::size_t s = 0; s < mesh.sections.size(); ++s) {
        std::vector<std::uint32_t> sorted;
        for (std::size_t i = 0; i < indices.size(); i += 3) {
            if (sectionOfTriangle(&indices[i]) == s) {
                sorted.insert(sorted.end(), &indices[i], &indices[i] + 3);
            }
        }
        if (sorted.empty()) {
            const std::uint32_t* largest = nullptr;
            for (std::size_t i = 0; i < original.size(); i += 3) {
                if (sectionOf[original[i]] == s && (!largest || areaOf(vertices, &original[i]) > areaOf(vertices, largest))) {
                    largest = &original[i];
                }
            }
            if (largest) {
                sorted.insert(sorted.end(), largest, largest + 3);
            }
        }
        out.sections.push_back(mesh.sections[s]);
        out.sections.back().triangles = sorted.size() / 3;
        std::map<std::uint32_t, std::uint32_t> position;
        for (std::size_t i = 0; i < sorted.size(); i += 3) {
            Triangle& triangle = out.triangles.emplace_back();
            for (std::size_t k = 0; k < 3; ++k) {
                const auto [it, isNew] = position.emplace(sorted[i + k], static_cast<std::uint32_t>(out.vertices.size()));
                if (isNew) {
                    out.vertices.push_back(vertices[sorted[i + k]]);
                    if (const std::size_t from = sectionOf[sorted[i + k]]; from != s) {
                        translateBones(out.vertices.back(), mesh.sections[from].bones, out.sections.back().bones);
                    }
                }
                triangle[k] = it->second;
            }
        }
    }
    return out;
}

void writeMesh(Output::Export& e, const Bounds& bounds, const Mesh& mesh, std::int32_t body, View guid) {
    const Tree tree(mesh);
    const auto vertices = static_cast<std::int32_t>(mesh.vertices.size()), triangles = static_cast<std::int32_t>(mesh.triangles.size());
    std::vector<std::int32_t> sectionOf;
    for (std::size_t s = 0; s < mesh.sections.size(); ++s) {
        sectionOf.insert(sectionOf.end(), mesh.sections[s].triangles, static_cast<std::int32_t>(s));
    }

    Writer& w = e.body;
    putVec(w, bounds.origin);
    putVec(w, bounds.extent);
    w.put(bounds.radius);
    w.put(body);
    for (double c : tree.box.low) {
        w.put(static_cast<float>(c));
    }
    for (double c : tree.box.high) {
        w.put(static_cast<float>(c));
    }
    w.putAs<std::int32_t>(6, static_cast<std::int32_t>(tree.nodes.size()));
    for (const auto& node : tree.nodes) {
        w.raw(node);
    }
    w.putAs<std::int32_t>(8, static_cast<std::int32_t>(tree.order.size()));
    for (std::size_t t : tree.order) {
        for (std::uint32_t i : mesh.triangles[t]) {
            w.put(static_cast<std::uint16_t>(i));
        }
        w.put(static_cast<std::uint16_t>(sectionOf[t]));
    }
    w.putAs<std::int32_t>(18, 0, 0, 0, 0, 1);    // version, unused, one level of detail

    Writer raw;    // the source that UDK rebuilds the mesh from
    for (std::size_t t = 0; t < mesh.triangles.size(); ++t) {
        const Triangle& corners = mesh.triangles[t];
        for (std::uint32_t i : corners) {
            putVec(raw, mesh.vertices[i].position);
        }
        for (std::uint32_t i : corners) {
            for (const Uv& uv : mesh.vertices[i].uv) {
                putVec(raw, uv);
            }
            raw.zeros((8 - Mesh::MAX_UV_SETS) * 8);
        }
        for (std::uint32_t i : corners) {
            raw.put(mesh.vertices[i].color);
        }
        raw.putAs<std::int32_t>(sectionOf[t], 0, 0, mesh.uvSets);    // material, fragment, smoothing, UV sets
        raw.zeros(2 * 36);    // tangents: worked out by UDK
        for (std::uint32_t i : corners) {
            putVec(raw, unpack(mesh.vertices[i].normal));
        }
        raw.putAs<std::int32_t>(0, 1);    // the normals are explicit
    }
    w.putAs<std::int32_t>(0, triangles, static_cast<std::int32_t>(raw.size()));
    e.bulk.push_back(w.size());
    w.putAs<std::int32_t>(0);
    w.raw(raw.bytes);

    w.put(static_cast<std::int32_t>(mesh.sections.size()));
    std::size_t first = 0;
    for (std::size_t k = 0; k < mesh.sections.size(); ++k) {
        const Mesh::Section& section = mesh.sections[k];
        std::int32_t low = INT32_MAX, high = 0;
        for (std::size_t t = first; t < first + section.triangles; ++t) {
            for (std::uint32_t i : mesh.triangles[t]) {
                low = std::min(low, static_cast<std::int32_t>(i));
                high = std::max(high, static_cast<std::int32_t>(i));
            }
        }
        const auto start = static_cast<std::int32_t>(3 * first), count = static_cast<std::int32_t>(section.triangles);
        w.put(section.material, section.collision, section.oldCollision, section.shadow, start, count, std::min(low, high), high,
            static_cast<std::int32_t>(k));
        w.putAs<std::int32_t>(1, start, count);    // one fragment: all of it
        w.putAs<std::uint8_t>(0);
        first += section.triangles;
    }

    w.putAs<std::int32_t>(12, vertices, 12, vertices);
    for (const Vertex& v : mesh.vertices) {
        putVec(w, v.position);
    }
    const auto uvSets = static_cast<std::size_t>(mesh.uvSets);
    const std::int32_t stride = 8 + (mesh.fullPrecision ? 8 : 4) * mesh.uvSets;
    w.putAs<std::int32_t>(mesh.uvSets, stride, vertices, mesh.fullPrecision, stride, vertices);
    for (const Vertex& v : mesh.vertices) {
        w.raw(v.tangent);
        w.raw(v.normal);
        for (std::size_t k = 0; k < uvSets; ++k) {
            if (mesh.fullPrecision) {
                putVec(w, v.uv[k]);
            }
            else {
                w.put(toHalf(v.uv[k][0]), toHalf(v.uv[k][1]));
            }
        }
    }
    if (mesh.hasColors && vertices) {
        w.putAs<std::int32_t>(4, vertices, 4, vertices);
        for (const Vertex& v : mesh.vertices) {
            w.put(v.color);
        }
    }
    else {
        w.putAs<std::int32_t>(0, 0);
    }
    w.put(vertices);

    std::vector<std::uint32_t> indices, wires, adjacency;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> edges;
    for (const Triangle& t : mesh.triangles) {
        indices.insert(indices.end(), t.begin(), t.end());
        for (std::size_t k = 0; k < 3; ++k) {
            edges.push_back(std::minmax(t[k], t[(k + 1) % 3]));
        }
        for (std::size_t k : { 0, 1, 2, 0, 1, 1, 2, 2, 0, 0, 1, 2 }) {
            adjacency.push_back(t[k]);
        }
    }
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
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
    for (std::size_t k = 0; k < 4; ++k) {
        w.put(k < uvSets ? streamingFactor(mesh, k) : 0.0f);
    }
    w.putAs<std::int32_t>(1, 0, 0);
}

std::size_t maxMeshSize(std::size_t vertices, std::size_t triangles, std::size_t sections, int uvSets, bool fullPrecision, bool hasColors) {
    // Collision tree with at most 2 nodes per 5 triangles, source triangle, indices, up to 3 edges, adjacency
    constexpr std::size_t PER_TRIANGLE = 3 + 8 + 372 + 6 + 12 + 24;
    const std::size_t perVertex = 12 + 8 + (fullPrecision ? 8 : 4) * static_cast<std::size_t>(uvSets) + (hasColors ? 4 : 0);
    return 320 + 49 * sections + PER_TRIANGLE * triangles + perVertex * vertices;
}

}
