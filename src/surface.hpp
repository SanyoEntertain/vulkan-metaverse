#pragma once
#include "scene.hpp"
#include <array>
#include <cstddef>

// A Gaussian in the affine chart of three local vertices. The cell centroid
// and ellipse axes are reconstructed in splat.vert, including for skinny faces.
struct Splat {
    uint32_t a, b, c;
    uint8_t i, j, divisions, inverted;
};
static_assert(sizeof(Splat)==16 && offsetof(Splat,i)==12);
struct Surface {
    std::array<uint32_t,3> counts{};
    std::vector<Splat> samples;
    bool cached{};
};
struct MeshView {
    std::span<const Vertex> vertices;
    std::span<const uint32_t> indices;
    MeshView(std::span<const Vertex>,std::span<const uint32_t>,const Primitive&);
    const Vertex& at(size_t i) const { return vertices[indices[i]]; }
    uint64_t key() const;
};
uint64_t hashBytes(std::span<const std::byte> bytes, uint64_t seed=14695981039346656037ull);
Surface surface(MeshView mesh, const std::filesystem::path& directory, bool cook=false);
