#pragma once

#include "scene.hpp"

#include <memory>

struct SDL_Window;

class Renderer {
public:
    Renderer(SDL_Window* window, Scene scene);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void resize();
    bool prepare(); // True when a drawable swapchain is ready.
    float aspect() const;
    bool draw(const Mat4& viewProjection, const char* capture);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
