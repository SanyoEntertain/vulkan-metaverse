#pragma once
#include "frame.hpp"

// Mirrors scene.frag: a global prefix for directional / unbounded lights,
// then finite spheres binned into screen tiles and 0.625 m view-depth slices.
struct LightGrid {
    struct Record { Vec4 centerRange, energyInner, directionOuter; };
    static constexpr uint32_t limit = 16384, nx = 48, ny = 27, nz = 48;
    static constexpr uint32_t cells = nx*ny*nz, maxRefs = 4*1024*1024;
    static constexpr uint32_t indexStart = limit*sizeof(Record);
    static constexpr uint32_t bytes = indexStart + (cells+1+maxRefs)*4;
    std::vector<Record> records;
    std::vector<uint32_t> indices, counts;
    void build(Frame& frame, const RenderSettings& settings, std::span<const Light> scene, Stats& stats);
};
