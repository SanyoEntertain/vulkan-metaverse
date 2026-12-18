#pragma once

#include "camera.hpp"
#include <array>
#include <cstdint>
#include <vector>

struct Lighting {
    float azimuth, elevation, power, sky, exposure, lamps;
    Vec3 sunColor, skyColor, bounce, horizon;
    bool moon{};
    float lampKelvin{2500};
    bool matches(const Lighting& b) const {
        return azimuth==b.azimuth && elevation==b.elevation && power==b.power && sky==b.sky &&
            lamps==b.lamps && lampKelvin==b.lampKelvin && length(sunColor-b.sunColor)==0;
    }
};
inline constexpr Lighting presets[] = {
    {150, 75, 6.4f, 1, .1f, 0, {1,.89f,.74f}, {.26f,.52f,1.05f}, {.35f,.30f,.25f}, {.84f,1.01f,1.23f}},
    {173, 15, 6.5f, .59f, .35f, 2.2f, {1,.38f,.12f}, {.24f,.30f,.67f}, {.41f,.26f,.19f}, {1.04f,.63f,.53f}},
    {-150, 69, .46f, .17f, .35f, 4.5f, {.52f,.70f,1}, {.12f,.21f,.42f}, {.34f,.40f,.55f}, {.23f,.36f,.63f}, true}
};

// Planckian locus in CIE xy, then XYZ to linear sRGB. Red-normalized so
// changing the warmth doesn't change the lamp's peak channel intensity.
inline Vec3 lampTint(float kelvin) {
    const float t = 1000.f/std::clamp(kelvin, 2000.f, 4000.f);
    const float x = ((-.2661239f*t-.2343589f)*t+.8776956f)*t+.179910f;
    const float y = kelvin <= 2222 ? ((-1.1063814f*x-1.3481102f)*x+2.18555832f)*x-.20219683f
                                  : ((-.9549476f*x-1.37418593f)*x+2.09137015f)*x-.16748867f;
    const float z = 1-x-y;
    const float red = 3.2406f*x-1.5372f*y-.4986f*z;
    return {1, (-.9689f*x+1.8758f*y+.0415f*z)/red, std::max(0.f,(.0557f*x-.204f*y+1.057f*z)/red)};
}

// Cube faces in +X,-X,+Y,-Y,+Z,-Z order, matching lampVisibility in pbr.glsl.
inline constexpr float lampNear = .06f, lampRange = 6.f;
inline Mat4 lampMatrix(Vec3 origin, unsigned face) {
    constexpr Vec3 forward[] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    constexpr Vec3 right[] = {{0,0,-1},{0,0,1},{1,0,0},{1,0,0},{1,0,0},{-1,0,0}};
    const auto f = forward[face], r = right[face], down = cross(r,f);
    Mat4 m;
    auto row = [&](int i, Vec3 axis, float bias = 0) {
        m.at(i,0) = axis.x; m.at(i,1) = axis.y; m.at(i,2) = axis.z;
        m.at(i,3) = bias-dot(axis,origin);
    };
    const float scale = lampRange/(lampRange-lampNear);
    row(0,r); row(1,down); row(2,f*scale,-lampNear*scale); row(3,f);
    return m;
}
inline constexpr const char* presetNames[] = {"Daylight", "Sunset", "Night"};
inline constexpr const char* debugNames[] = {"Final", "Base color", "Normals", "Roughness", "Metallic", "Emission", "Shadow", "Depth", "AO", "Indirect", "HDR", "Splat coverage", "Probe bounce", "SSGI"};

struct RenderSettings {
    int preset{}, debug{};
    Lighting light = presets[0];
    bool shadows{true}, ibl{true}, skyOcclusion{true}, ao{true}, bloom{true}, fxaa{true}, normals{true}, blend{true}, foliage{true};
    float aoRadius{.65f}, aoStrength{1.1f}, bloomStrength{.08f};
    std::vector<Vec3> lamps;
    ModelRegistry models;
    std::filesystem::path surfaceCache, giCache;
    bool probes{}, reflections{}, ssgi{};
    int lod{}; // 0: auto, 1..3: fixed
    float splatScale{1}, giStrength{1};
    bool shown(const Draw& d) const { return models.forLayer(d.layer).shown; }
    bool gaussian(const Draw& d) const { return models.forLayer(d.layer).gaussian; }
};

struct Stats {
    unsigned draws{}, triangles{}, total{}, activeLights{}, overflow{}, uploadBytes{};
    float gpuMs{}, geometryMiB{}, textureMiB{}, splatMiB{}, targetMiB{}, allocationMiB{};
    std::array<float,5> passes{};
    unsigned splats{}, splatDraws{}, cacheHits{}, coverage{};
    bool giAvailable{}, giValid{};
    double conversionMs{}, uploadMs{};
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
