#pragma once

#include "scene.hpp"

struct Camera {
    static constexpr float fovY = 1.04719755f;
    static constexpr float pitchLimit = 1.553343f;
    Vec3 position{};
    float yaw{};
    float pitch{};
    float scale{1};
    float speed{}; // Units/second; zero chooses a speed from the scene size.
    float verticalFov{fovY}, nearPlane{0.001f}, farPlane{1000.0f};

    Vec3 forward() const {
        return {std::cos(yaw)*std::cos(pitch), std::sin(pitch), std::sin(yaw)*std::cos(pitch)};
    }
    void aim(Vec3 direction) {
        yaw = std::atan2(direction.z, direction.x);
        pitch = std::clamp(std::asin(std::clamp(direction.y, -1.0f, 1.0f)), -pitchLimit, pitchLimit);
    }
    void setScale(const Bounds& bounds) {
        scale = bounds.radius();
        if (!(scale > 0) || !std::isfinite(scale)) scale = 1;
    }
    void frame(const Bounds& bounds, float aspect) {
        setScale(bounds);
        verticalFov = fovY;
        nearPlane = scale * 0.001f;
        farPlane = scale * 1000.0f;
        const Vec3 offset = normalized({0.55f, 0.32f, 1.0f});
        const float halfAngle = std::min(fovY * 0.5f, std::atan(std::tan(fovY * 0.5f) * aspect));
        position = bounds.center() + offset * (scale * (1.15f / std::sin(halfAngle)));
        aim(offset * -1.0f);
    }
    void startAt(const Bounds& bounds, const SceneCamera& source) {
        setScale(bounds);
        position = source.position;
        aim(source.forward);
        verticalFov = source.fovY;
        nearPlane = source.nearPlane;
        farPlane = source.farPlane;
    }
    void look(float dx, float dy) {
        yaw = std::remainder(yaw + dx * 0.0025f, 6.28318531f);
        pitch = std::clamp(pitch - dy * 0.0025f, -pitchLimit, pitchLimit);
    }
    void move(float forwardAxis, float rightAxis, float upAxis, float seconds, bool fast) {
        const Vec3 dir = forward();
        const Vec3 right = normalized(cross(dir, {0, 1, 0}));
        const Vec3 delta = dir * forwardAxis + right * rightAxis + Vec3{0, upAxis, 0};
        // Do not amplify input when two opposing directions nearly cancel.
        const float normalSpeed = speed > 0 ? speed : scale * 0.8f;
        position = position + delta * (normalSpeed * (fast ? 4.0f : 1.0f) * seconds / std::max(1.0f, length(delta)));
    }
    Mat4 viewProjection(float aspect) const {
        return perspective(verticalFov, aspect, nearPlane, farPlane) * viewMatrix(position, forward());
    }
};
