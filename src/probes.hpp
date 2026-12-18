#pragma once
#include "render_settings.hpp"

// SH L0/L1 convolved with a cosine, then six cones of incident radiance / mean hit distance.
struct Probe { Vec4 sh[4]{}, cones[6]{}; };
struct ProbeField {
    static constexpr int nx=12, ny=8, nz=12, count=nx*ny*nz;
    Vec4 origin{}, step{};
    std::array<Probe,3*count> probes{};
};
bool probeCache(ProbeField&,const Scene&,const RenderSettings&,bool bake);
