#pragma once

#include "render_settings.hpp"

struct Panel {
    bool open{true}, performance{};
    int camera{-1};
    void render(RenderSettings& settings, const Stats& stats, const std::vector<std::string>& layers,
                const std::vector<SceneCamera>& cameras, bool& reframe);
};
