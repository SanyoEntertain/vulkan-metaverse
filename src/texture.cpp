#include "scene.hpp"

#include <array>
#include <stdexcept>

namespace {
// Filter color in linear space. Tables avoid several pow() calls per texel on load.
struct Transfer {
    float decode[256];
    uint8_t encode[4097];
    Transfer() {
        for (int i = 0; i < 256; ++i) {
            const float x = i / 255.f;
            decode[i] = x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f);
        }
        for (int i = 0; i <= 4096; ++i) {
            const float x = i / 4096.f;
            encode[i] = uint8_t(.5f + 255 * (x <= .0031308f ? x * 12.92f : 1.055f * std::pow(x, 1/2.4f) - .055f));
        }
    }
};

std::vector<uint8_t> reduce(const std::vector<uint8_t>& src, unsigned w, unsigned h, Texture::Role role, float cutoff) {
    static const Transfer srgb;
    const unsigned nw = std::max(w/2, 1u), nh = std::max(h/2, 1u);
    std::vector<uint8_t> dst(size_t(nw)*nh*4);
    std::array<size_t, 256> histogram{};
    size_t covered = 0;
    const int threshold = int(std::ceil(cutoff * 255));
    const bool mask = threshold > 0 && threshold <= 255;
    for (unsigned y = 0; y < nh; ++y) {
        const unsigned top = uint64_t(y)*h/nh, bottom = uint64_t(y+1)*h/nh;
        for (unsigned x = 0; x < nw; ++x) {
            const unsigned left = uint64_t(x)*w/nw, right = uint64_t(x+1)*w/nw;
            float sum[4]{};
            for (unsigned j = top; j < bottom; ++j) {
                const auto* p = src.data() + (size_t(j)*w+left)*4;
                for (unsigned i = left; i < right; ++i, p += 4) {
                    for (int k = 0; k < 3; ++k) sum[k] += role == Texture::Role::color ? srgb.decode[p[k]] : float(p[k]);
                    sum[3] += p[3];
                    if (mask) covered += p[3] >= threshold;
                }
            }
            const float scale = 1.f / ((right-left)*(bottom-top));
            auto* out = dst.data() + (size_t(y)*nw+x)*4;
            if (role == Texture::Role::normal) {
                Vec3 n{sum[0]*scale-127.5f, sum[1]*scale-127.5f, sum[2]*scale-127.5f};
                n = dot(n,n) > .01f ? n * (127.5f / std::sqrt(dot(n,n))) : Vec3{0,0,127.5f};
                out[0] = uint8_t(n.x + 128); out[1] = uint8_t(n.y + 128); out[2] = uint8_t(n.z + 128);
            } else {
                for (int k = 0; k < 3; ++k) out[k] = role == Texture::Role::color ?
                    srgb.encode[int(sum[k]*scale*4096+.5f)] : uint8_t(sum[k]*scale+.5f);
            }
            out[3] = uint8_t(sum[3]*scale+.5f);
            if (mask) ++histogram[out[3]];
        }
    }
    // Choose an alpha scale whose discrete coverage is closest to the previous level.
    if (mask && covered && covered < size_t(w)*h) {
        const double target = double(covered)*nw*nh/(double(w)*h);
        double best = target;
        size_t count = 0;
        int boundary = 256;
        for (int i = 255; i > 0; --i) {
            count += histogram[i];
            const double error = std::abs(double(count) - target);
            if (error < best || (error == best && std::abs(i-threshold) < std::abs(boundary-threshold))) {
                best = error; boundary = i;
            }
        }
        for (size_t i = 3; i < dst.size(); i += 4) dst[i] = uint8_t(std::min(255, dst[i]*threshold/boundary));
    }
    return dst;
}
} // namespace

void prepareTexture(Texture& t, uint32_t maxSize, float cutoff) {
    if (!maxSize || !t.width || !t.height || t.rgba.size() != size_t(t.width)*t.height*4)
        throw std::runtime_error("Invalid texture dimensions");
    t.mips.clear();
    while (t.width > maxSize || t.height > maxSize) {
        t.rgba = reduce(t.rgba, t.width, t.height, t.role, cutoff);
        t.width = std::max(1u, t.width/2); t.height = std::max(1u, t.height/2);
    }
    if (!t.useMips) return;
    for (unsigned w = t.width, h = t.height; w > 1 || h > 1; w = std::max(w/2,1u), h = std::max(h/2,1u))
        t.mips.push_back(reduce(t.mips.empty() ? t.rgba : t.mips.back(), w, h, t.role, cutoff));
}
