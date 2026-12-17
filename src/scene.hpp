#pragma once

#include "math.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

struct Vertex {
    Vec3 position;
    Vec3 normal;
    Vec2 uv;
    Vec4 color{1, 1, 1, 1};
};

struct Texture {
    enum class Wrap { repeat, mirroredRepeat, clamp };
    uint32_t width{}, height{};
    std::vector<uint8_t> rgba;
    Wrap wrapU{Wrap::repeat}, wrapV{Wrap::repeat};
    bool linearMin{true}, linearMag{true};
};

struct Material {
    Vec4 baseColor{1, 1, 1, 1};
    uint32_t texture{}; // Slot zero is an opaque white fallback.
    float alphaCutoff{-1}; // Negative for opaque materials.
    bool doubleSided{};
    bool unlit{};
};

struct Primitive {
    uint32_t firstIndex{}, indexCount{};
    int32_t vertexOffset{};
    Material material;
};

struct Draw {
    Mat4 world;
    uint32_t primitive{};
    bool mirrored{};
};

struct SceneCamera {
    std::string name;
    Vec3 position, forward;
    float fovY{}, nearPlane{}, farPlane{}; // Zero farPlane means an infinite projection.
};

struct Scene {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<Texture> textures;
    std::vector<Primitive> primitives;
    std::vector<Draw> draws;
    std::vector<SceneCamera> cameras;
    Bounds bounds;
};

struct SceneLayer {
    std::filesystem::path path;
    Vec3 offset;
    bool cutout{}; // Treat BLEND primitives in this asset as an alpha mask.
};

Scene loadScene(const std::filesystem::path& path, bool cutout = false);
Scene loadComposition(const std::filesystem::path& base, std::span<const SceneLayer> addons);
