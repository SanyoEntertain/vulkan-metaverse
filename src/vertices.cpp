#include "assets.hpp"

namespace {
uint32_t snorm10(float x) {
    return uint32_t(int(std::round(std::clamp(x,-1.f,1.f)*511))) & 1023u;
}

uint32_t direction(Vec3 v) {
    return snorm10(v.x) | (snorm10(v.y)<<10) | (snorm10(v.z)<<20);
}

uint32_t unorm8(float x) { return uint32_t(x*255+.5f); }
}

std::vector<PackedVertex> packVertices(const Scene& scene) {
    std::vector<PackedVertex> result;
    result.reserve(scene.vertices.size());
    for (size_t i=0; i<scene.primitives.size(); ++i) {
        const auto& p = scene.primitives[i];
        const auto& m = p.material;
        const size_t end = i+1<scene.primitives.size() ? size_t(scene.primitives[i+1].vertexOffset) : scene.vertices.size();
        if (size_t(p.vertexOffset) != result.size() || end > scene.vertices.size()) return {};
        // A missing map samples the white fallback; its zeroed UV is irrelevant.
        using UV = Vec2 Vertex::*;
        UV fields[5]{};
        int count = 0;
        if (m.texture) fields[count++] = &Vertex::uv;
        if (m.normal) fields[count++] = &Vertex::normalUV;
        if (m.metalRough) fields[count++] = &Vertex::metalUV;
        if (m.emissive) fields[count++] = &Vertex::emissiveUV;
        if (m.occlusion) fields[count++] = &Vertex::occlusionUV;
        for (size_t j=p.vertexOffset; j<end; ++j) {
            const auto& v = scene.vertices[j];
            const auto uv = count ? v.*fields[0] : v.uv;
            for (int k=1; k<count; ++k) {
                const auto other = v.*fields[k];
                if (uv.x != other.x || uv.y != other.y) return {};
            }
            const auto c = v.color;
            if (std::min({c.x,c.y,c.z,c.w})<0 || std::max({c.x,c.y,c.z,c.w})>1) return {};
            const auto color = unorm8(c.x) | (unorm8(c.y)<<8) | (unorm8(c.z)<<16) | (unorm8(c.w)<<24);
            const auto t = v.tangent;
            const uint32_t sign = t.w < -.5f ? 3u : t.w > .5f ? 1u : 0u;
            result.push_back({v.position,uv,color,direction(v.normal),direction({t.x,t.y,t.z}) | (sign<<30)});
        }
    }
    return result;
}
