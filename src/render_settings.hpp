#pragma once

#include "camera.hpp"
#include <cstdint>
#include <vector>

struct Lighting {
    float azimuth, elevation, power, sky, exposure, lamps;
    Vec3 sunColor, skyColor, bounce;
};
inline constexpr Lighting presets[] = {
    {150, 75, 6.4f, 1, .1f, 0, {1,.86f,.67f}, {.48f,.68f,1.05f}, {.34f,.29f,.25f}},
    {168, 32, 8, .68f, .48f, 3, {1,.45f,.18f}, {.50f,.48f,.79f}, {.38f,.21f,.15f}},
    {210, 74, 1.15f, .40f, .65f, 7, {.43f,.61f,1}, {.24f,.38f,.70f}, {.15f,.17f,.26f}}
};
inline constexpr const char* presetNames[] = {"Daylight", "Sunset", "Night"};
inline constexpr const char* debugNames[] = {"Final", "Base color", "Normals", "Roughness", "Metallic", "Emission", "Shadow", "Depth", "AO", "Indirect", "HDR"};

struct RenderSettings {
    int preset{}, debug{};
    Lighting light = presets[0];
    bool shadows{true}, ibl{true}, skyOcclusion{true}, ao{true}, bloom{true}, fxaa{true}, normals{true}, blend{true}, foliage{true};
    float aoRadius{.65f}, aoStrength{1.1f}, bloomStrength{.08f};
    std::vector<uint8_t> visible;
    std::vector<Vec3> lamps;
};

struct Stats {
    unsigned draws{}, triangles{}, total{};
    float gpuMs{}, geometryMiB{}, textureMiB{};
};

// Vulkan clip space: -w <= x,y <= w and 0 <= z <= w. Test the most
// positive AABB corner per plane, directly in the primitive's local space.
inline bool inFrustum(const Mat4& m, const Bounds& b) {
    for (int i = 0; i < 6; ++i) {
        auto plane = [&](int col) {
            const float axis = m.at(i/2, col);
            return i == 4 ? axis : m.at(3,col) + (i%2 ? -axis : axis);
        };
        const float x = plane(0), y = plane(1), z = plane(2);
        if (x*(x > 0 ? b.high.x : b.low.x) + y*(y > 0 ? b.high.y : b.low.y) +
            z*(z > 0 ? b.high.z : b.low.z) + plane(3) < 0) return false;
    }
    return true;
}

// A single world-anchored orthographic map fits the whole static scene.
inline Mat4 sunMatrix(const Bounds& bounds, Vec3 sun) {
    auto view = viewMatrix(bounds.center(), sun * -1);
    Bounds box;
    for (int i = 0; i < 8; ++i) {
        const auto a = bounds.low, b = bounds.high;
        box.add(transformPoint(view, {i&1 ? a.x : b.x, i&2 ? a.y : b.y, i&4 ? a.z : b.z}));
    }
    const auto size = box.high - box.low;
    const float pad = std::max(.00001f, bounds.radius()*.005f);
    auto proj = Mat4::identity();
    proj.at(0,0) = 2/(size.x+pad); proj.at(1,1) = -2/(size.y+pad);
    proj.at(2,2) = -1/(size.z+pad); proj.at(2,3) = .5f;
    return proj * view;
}
