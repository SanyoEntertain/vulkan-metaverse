#pragma once

#include "scene.hpp"

// Positions and UVs stay FP32, including tiled texture coordinates.
struct PackedVertex {
    Vec3 position;
    Vec2 uv;
    uint32_t color, normal, tangent;
};
static_assert(sizeof(PackedVertex) == 32);

// Empty when the scene needs separate texture coordinates or HDR vertex color.
std::vector<PackedVertex> packVertices(const Scene& scene);

// Internal KTX2 profile: 2D, complete mip chain, BC5/BC7 or RGBA8 for cutouts.
uint64_t textureKey(std::span<const uint8_t> image, Texture::Role role, float cutoff);
bool readCooked(const std::filesystem::path& directory, uint64_t key, Texture& texture, uint32_t maxSize, bool cutout);
void writeCooked(const std::filesystem::path& directory, uint64_t key, const Texture& texture, bool cutout);
