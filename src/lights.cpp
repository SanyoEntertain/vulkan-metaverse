#include "lights.hpp"

void LightGrid::build(Frame& f, const RenderSettings& s, std::span<const Light> scene, Stats& stats) {
    records.clear();
    indices.clear();
    stats.overflow = 0;
    auto add = [&](const Light& l) {
        if (l.intensity <= 0) return;
        if (records.size() == limit) { ++stats.overflow; return; }
        const auto c = l.color*l.intensity;
        records.push_back({{l.position.x,l.position.y,l.position.z,l.directional ? -1.f : l.range},
                           {c.x,c.y,c.z,l.innerCos}, {l.direction.x,l.direction.y,l.direction.z,l.outerCos}});
    };
    for (const auto& l : scene) if (s.models.forLayer(l.layer).shown) add(l);
    // Values below -1 are outside the spot cosine domain. Encode the
    // fixture index there so sorting and clustering preserve the atlas slot.
    for (int i = 0; i < int(f.lampInfo.x); ++i) {
        Light lamp{s.lamps[i], {}, {f.lampColor.x,f.lampColor.y,f.lampColor.z}, f.lampInfo.y, lampRange};
        lamp.outerCos = -2.f-i;
        add(lamp);
    }
    stats.activeLights = uint32_t(records.size());
    const auto global = std::partition(records.begin(),records.end(),[](const Record& r) { return r.centerRange.w <= 0; });
    f.lampInfo.z = float(global-records.begin());
    f.lampInfo.w = global == records.end() ? 0.f : 1.f;
    if (global == records.end()) return;
    counts.assign(cells,0);
    auto bin = [&](auto visit) {
        for (auto it=global; it!=records.end(); ++it) {
            auto p = it->centerRange;
            Vec3 delta{p.x-f.eye.x,p.y-f.eye.y,p.z-f.eye.z};
            auto project = [&](Vec4 axis) { return dot(delta, {axis.x,axis.y,axis.z}); };
            float r = p.w, z = project(f.viewForward);
            if (z+r <= 0) continue;
            auto range = [&](Vec4 axis, int n) {
                // Project a conservative enclosing box, including near-plane crossings.
                float center = project(axis)/axis.w, half = r/std::abs(axis.w);
                float near = std::max(.00001f,z-r), far = std::max(near,z+r);
                float a = (center-half)/(center-half < 0 ? near : far);
                float b = (center+half)/(center+half > 0 ? near : far);
                return std::pair{int(std::clamp((a+1)*(.5f*n),0.f,float(n))),
                                 int(std::clamp((b+1)*(.5f*n)+1,0.f,float(n)))};
            };
            auto [x0,x1] = range(f.viewRight,nx);
            auto [y0,y1] = range(f.viewUp,ny);
            auto slice = [](float v) { return int(std::clamp(v*1.6f,0.f,float(nz-1))); };
            for (int k=slice(z-r); k<=slice(z+r); ++k)
                for (int y=y0; y<y1; ++y)
                    for (int x=x0; x<x1; ++x) visit((k*ny+y)*nx+x,uint32_t(it-records.begin()));
        }
    };
    bin([&](uint32_t cell, uint32_t) { ++counts[cell]; });
    indices.resize(cells+1);
    uint32_t end = cells+1;
    for (uint32_t i=0; i<cells; ++i) {
        indices[i] = end;
        end += counts[i];
        if (end > cells+1+maxRefs) {
            stats.overflow += end-(cells+1+maxRefs);
            end = cells+1+maxRefs;
        }
        counts[i] = indices[i];
    }
    indices[cells] = end;
    indices.resize(end);
    bin([&](uint32_t cell, uint32_t light) {
        if (counts[cell] < indices[cell+1]) indices[counts[cell]++] = light;
    });
}
