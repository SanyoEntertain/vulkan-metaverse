#include "ui.hpp"
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>

void Panel::render(RenderSettings& s, const Stats& stats, const std::vector<std::string>& layers,
                   const std::vector<SceneCamera>& cameras, bool& reframe) {
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    const auto& io = ImGui::GetIO();
    if (open) {
        ImGui::SetNextWindowPos({io.DisplaySize.x-16, 16}, ImGuiCond_FirstUseEver, {1,0});
        ImGui::SetNextWindowSize({348, 0}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSizeConstraints({260, 80}, {520, std::max(80.f, io.DisplaySize.y-32)});
        if (ImGui::Begin("Scene studio", &open)) {
            ImGui::TextDisabled("F1 Panel   F3 Stats   Esc Cursor");
            ImGui::SeparatorText("View");
            if (ImGui::BeginCombo("Camera", camera < 0 ? "Overview" : cameras[camera].name.c_str())) {
                for (int i = -1; i < int(cameras.size()); ++i) {
                    if (ImGui::Selectable(i < 0 ? "Overview" : cameras[i].name.c_str(), i == camera)) {
                        camera = i;
                        reframe = true;
                    }
                }
                ImGui::EndCombo();
            }
            if (ImGui::Combo("Light", &s.preset, presetNames, IM_ARRAYSIZE(presetNames))) s.light = presets[s.preset];
            ImGui::Combo("Channel", &s.debug, debugNames, IM_ARRAYSIZE(debugNames));
            ImGui::SliderFloat("Exposure", &s.light.exposure, -4, 4, "%.2f EV", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::CollapsingHeader("Sun and sky", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::SliderFloat("Azimuth", &s.light.azimuth, -180, 180, "%.0f deg");
                ImGui::SliderFloat("Elevation", &s.light.elevation, 1, 89, "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
                ImGui::SliderFloat(s.light.moon ? "Moon" : "Sun", &s.light.power, 0, s.light.moon ? 2.f : 16.f);
                ImGui::SliderFloat("Sky", &s.light.sky, 0, 3);
                if (!s.lamps.empty()) {
                    ImGui::SliderFloat("Lamps", &s.light.lamps, 0, 15, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                    ImGui::SliderFloat("Lamp tint", &s.light.lampKelvin, 2000, 4000, "%.0f K", ImGuiSliderFlags_AlwaysClamp);
                }
                float tint[] = {s.light.sunColor.x, s.light.sunColor.y, s.light.sunColor.z};
                if (ImGui::ColorEdit3("Tint", tint, ImGuiColorEditFlags_NoInputs)) s.light.sunColor = {tint[0], tint[1], tint[2]};
                ImGui::SameLine(); ImGui::Checkbox("Shadows", &s.shadows);
            }
            if (ImGui::CollapsingHeader("Rendering", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Checkbox("Sky IBL", &s.ibl); ImGui::SameLine(145); ImGui::Checkbox("Normal maps", &s.normals);
                ImGui::Checkbox("Sky occlusion", &s.skyOcclusion);
                ImGui::Checkbox("GTAO", &s.ao); ImGui::SameLine(145); ImGui::Checkbox("FXAA", &s.fxaa);
                ImGui::Checkbox("Bloom", &s.bloom); ImGui::SameLine(145); ImGui::Checkbox("Blend / decals", &s.blend);
                ImGui::Checkbox("Leaf and fabric lighting", &s.foliage);
                if (s.ao) {
                    ImGui::SliderFloat("AO radius", &s.aoRadius, .05f, 2.f);
                    ImGui::SliderFloat("AO strength", &s.aoStrength, 0, 2);
                }
                if (s.bloom) ImGui::SliderFloat("Glow", &s.bloomStrength, 0, .4f);
            }
            if (layers.size()>1 && ImGui::CollapsingHeader("Add-ons")) {
                for (size_t i = 1; i < layers.size(); ++i) {
                    ImGui::PushID(int(i));
                    bool visible = s.visible[i];
                    auto label = layers[i];
                    if (label.starts_with("NewSponza_")) label.erase(0,10);
                    if (label.ends_with("_glTF")) label.resize(label.size()-5);
                    label = std::to_string(i) + "  " + label;
                    if (ImGui::Checkbox(label.c_str(), &visible)) s.visible[i] = visible;
                    ImGui::PopID();
                }
            }
        }
        ImGui::End();
    }
    if (performance) {
        ImGui::SetNextWindowPos({14,14}, ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(.86f);
        if (ImGui::Begin("Timing", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs)) {
            ImGui::Text("%.1f FPS   %.2f ms / frame", io.Framerate, 1000.f/io.Framerate);
            if (stats.gpuMs > 0) ImGui::Text("GPU %.2f ms", stats.gpuMs);
            ImGui::Text("%u / %u draws   %.2f M tris", stats.draws, stats.total, stats.triangles/1.e6f);
            ImGui::Text("Mesh %.0f MiB   Maps %.0f MiB", stats.geometryMiB, stats.textureMiB);
            ImGui::Text("Lights %u   Overflow %u",stats.activeLights,stats.overflow);
            ImGui::Text("Light upload %.2f MiB", stats.uploadBytes/1048576.f);
        }
        ImGui::End();
    }
    ImGui::Render();
}
