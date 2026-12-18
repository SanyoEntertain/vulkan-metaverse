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
    Vec4 tangent{};
    Vec2 normalUV, metalUV, emissiveUV, occlusionUV;
};

struct Texture {
    enum class Wrap { repeat, mirroredRepeat, clamp };
    uint32_t width{}, height{};
    std::vector<uint8_t> rgba;
    Wrap wrapU{Wrap::repeat}, wrapV{Wrap::repeat};
    bool linearMin{true}, linearMag{true};
    enum class Role { color, normal, data } role{Role::color};
    bool useMips{true}, linearMips{true};
    std::vector<std::vector<uint8_t>> mips; // Additional levels, excluding rgba.
    // For BC textures, rgba and mips contain complete 16-byte 4x4 blocks.
    enum class Encoding { rgba8, bc5, bc7 } encoding{Encoding::rgba8};
    uint64_t sourceKey{};
    uint64_t cacheKey{}; // Nonzero only when a cooked asset was verified.
};

struct Material {
    Vec4 baseColor{1, 1, 1, 1};
    uint32_t texture{}; // Slot zero is an opaque white fallback.
    float alphaCutoff{-1}; // Negative for opaque materials.
    bool doubleSided{};
    bool unlit{}, blend{}, foliage{}, fabric{};
    uint32_t normal{}, metalRough{}, emissive{}, occlusion{};
    Vec3 emission{};
    float metallic{1}, roughness{1}, normalScale{1}, occlusionStrength{1};
    std::string name;
};

struct Primitive {
    uint32_t firstIndex{}, indexCount{};
    int32_t vertexOffset{};
    Material material;
    Bounds bounds;
};

struct Draw {
    Mat4 world;
    uint32_t primitive{};
    bool mirrored{};
    uint32_t layer{};
    uint32_t nodeGroup{}; // First draw of the same mesh instance, local to its layer.
    enum class Fixture { none, housing, glass, bulb } fixture{};
    uint32_t lampIndex{};
};

struct SceneCamera {
    std::string name;
    Vec3 position, forward;
    float fovY{}, nearPlane{}, farPlane{}; // Zero farPlane means an infinite projection.
};

struct Light {
    Vec3 position, direction, color;
    float intensity{}, range{}; // cd (lux for directional); zero range means unbounded.
    float innerCos{}, outerCos{-1};
    bool directional{};
    uint32_t layer{};
};

struct Scene {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<Texture> textures;
    std::vector<Primitive> primitives;
    std::vector<Draw> draws;
    std::vector<SceneCamera> cameras;
    std::vector<Light> lights;
    std::vector<std::string> layerNames;
    std::vector<Vec3> lampAnchors; // Optional named markers from the base scene, not authored intensities.
    Bounds bounds;
};

// Opt-in, per-instance overrides; never modify shared glTF materials.
inline constexpr size_t maxLamps = 24;
std::vector<Vec3> bindSponzaLamps(Scene& scene);

struct ModelTag {
    std::string id, label;
    bool environment{true};
};

struct SceneLayer {
    std::filesystem::path path;
    Vec3 offset;
    bool cutout{}; // Treat BLEND primitives in this asset as an alpha mask.
    float yawDegrees{}, scale{1};
    bool groundAnchor{}; // Place the source bounds' bottom center at offset instead of its origin.
    ModelTag tag;
};

// One control per asset type, one spatial bound per placement. A placement can
// contain multiple mesh nodes, materials and lights, all using the same group.
struct ModelGroup {
    ModelTag tag;
    uint32_t count{}, draws{};
    Bounds bounds, representative;
    bool shown{true}, gaussian{};
};
struct ModelInstance {
    size_t group{};
    Bounds bounds;
};
struct ModelRegistry {
    std::vector<ModelGroup> groups;
    std::vector<ModelInstance> instances; // indexed by Draw::layer and Light::layer
    Bounds environmentBounds;
    std::vector<uint8_t> beforeSolo;

    const ModelGroup& forLayer(size_t layer) const { return groups[instances[layer].group]; }
    bool environmentVisible() const;
    void solo(size_t index);
    void restore();
    void reset();
    std::vector<size_t> sweepTargets() const;
};
ModelRegistry registerModels(const Scene& scene, std::span<const SceneLayer> addons = {},
                             ModelTag base = {"scene", "Scene"});

void prepareTexture(Texture& texture, uint32_t maxSize, float cutoff = -1);
Scene loadScene(const std::filesystem::path& path, bool cutout = false, uint32_t maxSize = 2048);
struct AssetCache {
    std::filesystem::path directory;
    bool cook{}; // Headless conversion only. Runtime never writes to disk.
};
Scene loadComposition(const std::filesystem::path& base, std::span<const SceneLayer> addons, uint32_t maxSize = 2048,
                      const AssetCache& cache = {});
