#pragma once

#include "render_settings.hpp"
#include <numbers>

// CPU counterparts of shaders/frame.glsl. All UBO fields are vec4 or mat4.
struct Frame {
    Mat4 viewProjection, lightProjection;
    Vec4 eye, viewRight, viewUp, viewForward, sun, sunColor, sky, ground, postParams, projection;
    Mat4 skyProjection[5];
    Vec4 lampInfo{}, lamps[maxLamps]{}, lampColor, horizon;
    Vec4 screen{}, gi{};
    Mat4 previous{};
    Frame(const Camera& camera, float aspect, const Bounds& bounds, const RenderSettings& s, bool gamma) {
        const auto& l = s.light;
        const float az = l.azimuth * std::numbers::pi_v<float>/180;
        const float el = l.elevation * std::numbers::pi_v<float>/180;
        const Vec3 dir{std::cos(az)*std::cos(el), std::sin(el), std::sin(az)*std::cos(el)};
        const auto forward = camera.forward();
        const auto right = normalized(cross(forward, {0,1,0}));
        const auto up = cross(right,forward);
        const auto p = perspective(camera.verticalFov, aspect, camera.nearPlane, camera.farPlane);
        auto v4 = [](Vec3 v, float w) -> Vec4 { return {v.x,v.y,v.z,w}; };
        viewProjection = p * viewMatrix(camera.position,forward);
        lightProjection = sunMatrix(bounds, dir);
        eye = v4(camera.position, std::exp2(l.exposure));
        viewRight = v4(right, 1.f/p.at(0,0));
        viewUp = v4(up, 1.f/p.at(1,1));
        viewForward = v4(forward, float(s.debug));
        sun = v4(dir, l.power);
        sunColor = v4(l.sunColor, s.shadows ? 1.f : 0.f);
        sky = v4(l.skyColor, l.sky);
        ground = v4(l.bounce, s.ibl ? 1.f : 0.f);
        postParams = {s.aoRadius, s.ao ? s.aoStrength : 0.f, s.bloom ? s.bloomStrength : 0.f, s.fxaa ? 1.f : 0.f};
        projection = {p.at(2,2), p.at(2,3), gamma ? 1.f : 0.f, s.skyOcclusion ? 1.f : 0.f};
        horizon = v4(l.horizon, l.moon ? 1.f : 0.f);
        lampColor = v4(lampTint(l.lampKelvin), lampNear);
        if (!s.lamps.empty() && s.models.forLayer(0).shown) {
            const size_t count = std::min(s.lamps.size(), std::size(lamps));
            lampInfo = {l.lamps > 0 ? float(count) : 0.f,l.lamps,0,0};
            for (size_t i = 0; i < count; ++i) lamps[i] = v4(s.lamps[i],lampRange);
        }
        constexpr Vec3 directions[] = {{.001f,1,0},{1.25f,1,0},{-1.25f,1,0},{0,1,1.25f},{0,1,-1.25f}};
        for (int i = 0; i < 5; ++i) skyProjection[i] = sunMatrix(bounds, normalized(directions[i]));
    }
};
static_assert(sizeof(Frame) == 1136);

// Split-sum lighting for an axisymmetric procedural sky. RG stores the filtered
// weights of sky and zenith vs reflection elevation; BA integrates the two
// Fresnel terms vs N.V. Row 63 is cosine-weighted diffuse, rows 0..62 GGX.
inline Texture skyLut() {
    constexpr int size = 64, samples = 256;
    Texture t;
    t.role = Texture::Role::data;
    t.width = t.height = size;
    t.rgba.resize(size*size*4);
    t.wrapU = t.wrapV = Texture::Wrap::clamp;
    t.useMips = false;
    auto pack = [](float x) { return uint8_t(std::clamp(x, 0.f, 1.f)*255+.5f); };
    for (int y = 0; y < size; ++y) {
        const float rough = std::max(.03f, y/62.f), a = rough*rough;
        const bool diffuse = y == 63;
        for (int x = 0; x < size; ++x) {
            const float nv = (x+.5f)/size, elev = nv*2-1;
            float visible = 0, zenith = 0, weight = 0, scale = 0, bias = 0;
            for (int i = 0; i < samples; ++i) {
                const float u = (i+.5f)/samples, phi = i*2.39996323f;
                const float nh = std::sqrt((1-u)/(1+(a*a-1)*u));
                const float nl = diffuse ? std::sqrt(u) : 2*nh*nh-1;
                if (nl > 0) {
                    const float height = elev*nl + std::sqrt((1-elev*elev)*(1-nl*nl))*std::cos(phi);
                    const float w = diffuse ? 1.f : nl;
                    visible += height > 0 ? w : 0;
                    zenith += std::max(0.f,height)*w;
                    weight += w;
                }
                const float vh = nv*nh + std::sqrt((1-nv*nv)*(1-nh*nh))*std::cos(phi);
                const float l = 2*vh*nh-nv;
                if (l <= 0) continue;
                auto g = [a](float n) { return 2*n/(n+std::sqrt(a*a+(1-a*a)*n*n)); };
                const float value = g(nv)*g(l)*vh/(nh*nv);
                const float fresnel = std::pow(1-vh,5.f);
                scale += value*(1-fresnel);
                bias += value*fresnel;
            }
            auto* pixel = &t.rgba[(y*size+x)*4];
            pixel[0] = pack(visible/weight); pixel[1] = pack(zenith/weight);
            pixel[2] = pack(scale/samples); pixel[3] = pack(bias/samples);
        }
    }
    return t;
}
