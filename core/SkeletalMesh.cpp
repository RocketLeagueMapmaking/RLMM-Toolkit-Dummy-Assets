#include "SkeletalMesh.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace dummyassets {

namespace {

using Vertex = Mesh::Vertex;
using Packed = Mesh::Packed;

bool isRigid(const Vertex& v) {
    return v.weights[0] == 255;
}

// What one section draws. In UDK, each has its own vertices, and those with only one bone come first
struct Chunk {
    std::size_t firstVertex = 0, rigid = 0, soft = 0;
    std::int32_t influences = 1;    // the most of any vertex
};

struct Arranged {
    std::vector<const Vertex*> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<Chunk> chunks;
};

Arranged arrange(const Mesh& mesh) {
    Arranged out;
    std::size_t first = 0;
    for (const Mesh::Section& section : mesh.sections) {
        Chunk& chunk = out.chunks.emplace_back();
        chunk.firstVertex = out.vertices.size();
        std::set<std::pair<bool, std::uint32_t>> used;    // otherwise in the original order
        for (std::size_t t = first; t < first + section.triangles; ++t) {
            for (std::uint32_t i : mesh.triangles[t]) {
                used.emplace(!isRigid(mesh.vertices[i]), i);
            }
        }
        std::map<std::uint32_t, std::uint32_t> position;
        for (const auto& [isSoft, i] : used) {
            const Vertex& v = mesh.vertices[i];
            position[i] = static_cast<std::uint32_t>(out.vertices.size());
            out.vertices.push_back(&v);
            ++(isSoft ? chunk.soft : chunk.rigid);
            const auto influences = std::count_if(v.weights.begin(), v.weights.end(), [](std::uint8_t w) { return w > 0; });
            chunk.influences = std::max(chunk.influences, static_cast<std::int32_t>(influences));
        }
        for (std::size_t t = first; t < first + section.triangles; ++t) {
            for (std::uint32_t i : mesh.triangles[t]) {
                out.indices.push_back(position[i]);
            }
        }
        first += section.triangles;
    }
    return out;
}

template <class T>
void putAll(Writer& w, const T& values) {
    for (const auto& v : values) {
        w.put(v);
    }
}

// The V direction of the texture. It is only stored in the source vertices, and worked out from the others elsewhere
Packed bitangent(const Vertex& v) {
    const auto unpack = [](std::uint8_t b) { return static_cast<float>(b) / 127.5f - 1; };
    const float sign = v.normal[3] < 128 ? -1.0f : 1.0f;
    Packed out { 0, 0, 0, 128 };
    for (std::size_t k = 0; k < 3; ++k) {
        const std::size_t a = (k + 1) % 3, b = (k + 2) % 3;
        const float value = sign * (unpack(v.normal[a]) * unpack(v.tangent[b]) - unpack(v.normal[b]) * unpack(v.tangent[a]));
        out[k] = static_cast<std::uint8_t>(std::clamp(value * 127.5f + 127.5f, 0.0f, 255.0f));
    }
    return out;
}

void putSourceVertex(Writer& w, const Vertex& v) {
    putAll(w, v.position);
    w.raw(v.tangent);
    w.raw(bitangent(v));
    w.raw(View(v.normal).first(3));
    w.putAs<std::uint8_t>(128);
    for (const Mesh::Uv& uv : v.uv) {
        putAll(w, uv);
    }
    w.put(v.color);
}

void putCount(Writer& w, std::size_t count) {
    w.putAs<std::int32_t>(count);
}

}

Mesh skeletalBox(const SkeletalMesh& source) {
    Bounds bounds = source.bounds;
    if (source.mesh.triangles.empty()) {
        for (float& x : bounds.extent) {
            x /= 2;
        }
    }
    else {
        Mesh::Vec low = source.mesh.vertices[source.mesh.triangles[0][0]].position, high = low;
        for (const Triangle& t : source.mesh.triangles) {
            for (std::uint32_t i : t) {
                for (std::size_t k = 0; k < 3; ++k) {
                    low[k] = std::min(low[k], source.mesh.vertices[i].position[k]);
                    high[k] = std::max(high[k], source.mesh.vertices[i].position[k]);
                }
            }
        }
        for (std::size_t k = 0; k < 3; ++k) {
            bounds.origin[k] = (low[k] + high[k]) / 2;
            bounds.extent[k] = (high[k] - low[k]) / 2;
        }
    }
    std::vector<std::int32_t> slots;
    for (const Mesh::Section& s : source.mesh.sections) {
        slots.push_back(s.material);
    }
    for (std::size_t i = 0; source.mesh.sections.empty() && i < std::max<std::size_t>(source.materials.size(), 1); ++i) {
        slots.push_back(static_cast<std::int32_t>(i));
    }
    Mesh mesh = boxMesh(bounds, slots);
    for (Mesh::Section& s : mesh.sections) {
        s.bones = { 0 };
    }
    for (Vertex& v : mesh.vertices) {
        v.weights = { 255, 0, 0, 0 };
        v.normal[3] = 255;    // boxMesh() has it the way static meshes do
    }
    return mesh;
}

void writeSkeletalMesh(Output& output, Output::Export& e, const SkeletalMesh& source, const Mesh& mesh, std::int32_t clothing) {
    const Arranged arranged = arrange(mesh);
    const std::vector<const Vertex*>& vertices = arranged.vertices;
    Writer& w = e.body;
    putAll(w, source.bounds.origin);
    putAll(w, source.bounds.extent);
    w.put(source.bounds.radius);
    putCount(w, source.materials.size());
    putAll(w, source.materials);
    putAll(w, source.origin);
    putAll(w, source.rotation);
    putCount(w, source.bones.size());
    for (const Bone& b : source.bones) {
        output.name(w, b.name);
        w.put(b.flags);
        putAll(w, b.pose);
        w.put(b.children, b.parent, b.color);
    }
    w.put(source.depth);

    putCount(w, 1);    // levels of detail
    putCount(w, mesh.sections.size());
    std::size_t firstIndex = 0;
    for (std::size_t s = 0; s < mesh.sections.size(); ++s) {
        w.putAs<std::int16_t>(mesh.sections[s].material, s);    // and the chunk
        w.putAs<std::int32_t>(firstIndex, mesh.sections[s].triangles);
        w.putAs<std::uint8_t>(0);    // the triangles are not sorted
        firstIndex += 3 * mesh.sections[s].triangles;
    }
    const std::uint8_t indexSize = vertices.size() > 65535 ? 4 : 2;
    w.putAs<std::int32_t>(1);    // the processor can read them
    w.put(indexSize);
    w.putAs<std::int32_t>(indexSize, arranged.indices.size());
    for (std::uint32_t i : arranged.indices) {
        if (indexSize == 2) {
            w.put(static_cast<std::uint16_t>(i));
        }
        else {
            w.put(i);
        }
    }

    std::vector<std::uint16_t> active;
    for (const Mesh::Section& s : mesh.sections) {
        for (std::uint16_t bone : s.bones) {
            if (std::find(active.begin(), active.end(), bone) == active.end()) {
                active.push_back(bone);
            }
        }
    }
    putCount(w, active.size());
    putAll(w, active);

    putCount(w, arranged.chunks.size());
    for (std::size_t s = 0; s < arranged.chunks.size(); ++s) {
        const Chunk& chunk = arranged.chunks[s];
        const auto first = vertices.begin() + static_cast<std::ptrdiff_t>(chunk.firstVertex);
        const auto soft = first + static_cast<std::ptrdiff_t>(chunk.rigid), end = soft + static_cast<std::ptrdiff_t>(chunk.soft);
        putCount(w, chunk.firstVertex);
        putCount(w, chunk.rigid);
        for (auto v = first; v != soft; ++v) {
            putSourceVertex(w, **v);
            w.put((*v)->bones[0]);
        }
        putCount(w, chunk.soft);
        for (auto v = soft; v != end; ++v) {
            putSourceVertex(w, **v);
            w.raw((*v)->bones);
            w.raw((*v)->weights);
        }
        putCount(w, mesh.sections[s].bones.size());
        putAll(w, mesh.sections[s].bones);
        w.putAs<std::int32_t>(chunk.rigid, chunk.soft, chunk.influences);
    }
    w.putAs<std::int32_t>(0, vertices.size());    // the size in memory
    putCount(w, source.requiredBones.size());
    w.raw(source.requiredBones);

    // Which point of the source a vertex was made from
    std::map<Mesh::Vec, std::int32_t> points;
    w.putAs<std::int32_t>(0, vertices.size(), 4 * vertices.size());
    e.bulk.push_back(w.size());
    w.putAs<std::int32_t>(0);
    for (const Vertex* v : vertices) {
        w.put(points.emplace(v->position, static_cast<std::int32_t>(points.size())).first->second);
    }

    const std::int32_t stride = 28 + (mesh.fullPrecision ? 8 : 4) * mesh.uvSets;
    w.putAs<std::int32_t>(mesh.uvSets, mesh.uvSets, mesh.fullPrecision, 1);    // positions could be compressed, but UDK does not do it
    w.put(1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f);
    w.putAs<std::int32_t>(stride, vertices.size());
    for (const Vertex* v : vertices) {
        w.raw(v->tangent);
        w.raw(v->normal);
        w.raw(v->bones);
        w.raw(v->weights);
        putAll(w, v->position);
        for (std::size_t k = 0; k < static_cast<std::size_t>(mesh.uvSets); ++k) {
            for (float x : v->uv[k]) {
                if (mesh.fullPrecision) {
                    w.put(x);
                }
                else {
                    w.put(toHalf(x));
                }
            }
        }
    }
    if (mesh.hasColors) {
        w.putAs<std::int32_t>(4, vertices.size());
        for (const Vertex* v : vertices) {
            w.put(v->color);
        }
    }
    w.putAs<std::int32_t>(0);    // no other influences
    w.putAs<std::int32_t>(1);    // no adjacency: UDK does not store any for these meshes, either
    w.putAs<std::uint8_t>(2);
    w.putAs<std::int32_t>(2, 0);

    putCount(w, source.bones.size());    // finds bones by name
    for (std::size_t i = 0; i < source.bones.size(); ++i) {
        output.name(w, source.bones[i].name);
        w.putAs<std::int32_t>(i);
    }
    w.putAs<std::int32_t>(0, 0, 0);    // no collision per polygon, no bones that break off
    putCount(w, static_cast<std::size_t>(clothing));
    w.zeros(4 * static_cast<std::size_t>(clothing));
    w.putAs<std::int32_t>(4);
    for (std::size_t k = 0; k < 4; ++k) {
        w.put(k < static_cast<std::size_t>(mesh.uvSets) ? streamingFactor(mesh, k) : 0.0f);
    }
    w.putAs<std::int32_t>(0);    // no source data
}

std::size_t maxSkeletalMeshSize(std::size_t vertices, std::size_t triangles, std::size_t sections, std::size_t bones, std::size_t materials,
    int uvSets, bool fullPrecision, bool hasColors) {
    // Source vertex, its point, the one that is drawn
    const std::size_t perVertex = 68 + 4 + 28 + (fullPrecision ? 8 : 4) * static_cast<std::size_t>(uvSets) + (hasColors ? 4 : 0);
    const std::size_t perIndex = vertices > 65535 ? 4 : 2;
    return 400 + 4 * materials + (52 + 12 + 1 + 2) * bones + (13 + 28 + 2 * bones + 4) * sections + 3 * perIndex * triangles + perVertex * vertices;
}

}
