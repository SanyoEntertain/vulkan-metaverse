#pragma once

#include "render_settings.hpp"

#include <memory>

struct SDL_Window;

class Renderer {
public:
    struct NoBlockCompression {};
    Renderer(SDL_Window* window, Scene scene, const RenderSettings& settings);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void resize();
    bool prepare(); // True when a drawable swapchain is ready.
    float aspect() const;
    const Stats& stats() const;
    bool draw(const Camera& camera, const RenderSettings& settings, const char* capture);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
