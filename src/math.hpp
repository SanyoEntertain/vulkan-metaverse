#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

struct Vec2 { float x{}, y{}; };
struct Vec3 { float x{}, y{}, z{}; };
struct Vec4 { float x{}, y{}, z{}, w{}; };

inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
inline Vec3 operator*(Vec3 a, float b) { return {a.x*b, a.y*b, a.z*b}; }
inline float dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
}
inline float length(Vec3 a) { return std::hypot(a.x, a.y, a.z); }
inline Vec3 normalized(Vec3 a) {
    const float n = length(a);
    return n > 0 ? Vec3{a.x/n, a.y/n, a.z/n} : Vec3{};
}
inline bool finite(Vec3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

// Column-major, as used by glTF and GLSL.
struct Mat4 {
    float data[16]{};
    float& at(int row, int col) { return data[col * 4 + row]; }
    float at(int row, int col) const { return data[col * 4 + row]; }
    static Mat4 identity() {
        Mat4 m;
        for (int i = 0; i < 4; ++i) m.at(i, i) = 1;
        return m;
    }
};

inline Mat4 operator*(const Mat4& a, const Mat4& b) {
    Mat4 m;
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row)
            for (int k = 0; k < 4; ++k) m.at(row, col) += a.at(row, k) * b.at(k, col);
    return m;
}

inline Vec3 transformPoint(const Mat4& m, Vec3 p) {
    return {
        m.at(0, 0)*p.x + m.at(0, 1)*p.y + m.at(0, 2)*p.z + m.at(0, 3),
        m.at(1, 0)*p.x + m.at(1, 1)*p.y + m.at(1, 2)*p.z + m.at(1, 3),
        m.at(2, 0)*p.x + m.at(2, 1)*p.y + m.at(2, 2)*p.z + m.at(2, 3),
    };
}

inline bool mirrored(const Mat4& m) {
    return dot(cross({m.data[0], m.data[1], m.data[2]}, {m.data[4], m.data[5], m.data[6]}),
               {m.data[8], m.data[9], m.data[10]}) < 0;
}

inline Mat4 viewMatrix(Vec3 eye, Vec3 forward) {
    const Vec3 right = normalized(cross(forward, {0, 1, 0}));
    const Vec3 up = cross(right, forward);
    Mat4 m = Mat4::identity();
    m.at(0, 0) = right.x; m.at(0, 1) = right.y; m.at(0, 2) = right.z;
    m.at(1, 0) = up.x; m.at(1, 1) = up.y; m.at(1, 2) = up.z;
    m.at(2, 0) = -forward.x; m.at(2, 1) = -forward.y; m.at(2, 2) = -forward.z;
    m.at(0, 3) = -dot(right, eye);
    m.at(1, 3) = -dot(up, eye);
    m.at(2, 3) = dot(forward, eye);
    return m;
}

inline Mat4 perspective(float fovY, float aspect, float nearPlane, float farPlane) {
    const float f = 1.0f / std::tan(fovY * 0.5f);
    Mat4 m;
    m.at(0, 0) = f / aspect;
    m.at(1, 1) = -f; // Vulkan framebuffer Y points down.
    m.at(2, 2) = farPlane > 0 ? farPlane / (nearPlane - farPlane) : -1.0f;
    m.at(2, 3) = nearPlane * m.at(2, 2);
    m.at(3, 2) = -1;
    return m;
}

struct Bounds {
    static constexpr float inf = std::numeric_limits<float>::infinity();
    Vec3 low{inf, inf, inf};
    Vec3 high{-inf, -inf, -inf};
    void add(Vec3 p) {
        low = {std::min(low.x,p.x), std::min(low.y,p.y), std::min(low.z,p.z)};
        high = {std::max(high.x,p.x), std::max(high.y,p.y), std::max(high.z,p.z)};
    }
    Vec3 center() const { return low * 0.5f + high * 0.5f; }
    float radius() const { return length(high * 0.5f - low * 0.5f); }
};
