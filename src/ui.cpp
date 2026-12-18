#include "ui.hpp"
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>

namespace {
void modelSection(ModelRegistry& models, bool environment, int& focus, bool& reframe) {
    unsigned total=0, shown=0;
    for (const auto& g:models.groups) if (g.tag.environment==environment) {
        total+=g.count;
        if (g.shown) shown+=g.count;
    }
    if (!total) return;
    const auto title=std::string(environment?"Environment  ":"Test Models  ")+std::to_string(shown)+" / "+std::to_string(total);
    ImGui::PushID(int(environment));
    if (ImGui::TreeNodeEx("section",ImGuiTreeNodeFlags_DefaultOpen,"%s",title.c_str())) {
        auto set=[&](bool ModelGroup::*field,bool value){
            for (auto& g:models.groups) if (g.tag.environment==environment) g.*field=value;
        };
        if (ImGui::SmallButton("Show All")) set(&ModelGroup::shown,true);
        ImGui::SameLine(); if (ImGui::SmallButton("Hide All")) set(&ModelGroup::shown,false);
        ImGui::SameLine(); if (ImGui::SmallButton("Polygon")) set(&ModelGroup::gaussian,false);
        ImGui::SameLine(); if (ImGui::SmallButton("Gaussian")) set(&ModelGroup::gaussian,true);
        if (ImGui::BeginTable("groups",4,ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Model",ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Count",ImGuiTableColumnFlags_WidthFixed,32);
            ImGui::TableSetupColumn("Mode",ImGuiTableColumnFlags_WidthFixed,110);
            ImGui::TableSetupColumn("View",ImGuiTableColumnFlags_WidthFixed,100);
            for (size_t i=0;i<models.groups.size();++i) {
                auto& g=models.groups[i];
                if (g.tag.environment!=environment) continue;
                ImGui::PushID(g.tag.id.c_str());
                ImGui::TableNextColumn();
                ImGui::Checkbox(g.tag.label.c_str(),&g.shown);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show / Hide %s (%s)",g.tag.label.c_str(),g.tag.id.c_str());
                ImGui::TableNextColumn(); ImGui::TextDisabled("x%u",g.count);
                ImGui::TableNextColumn(); ImGui::SetNextItemWidth(-1);
                ImGui::BeginDisabled(!g.draws);
                int mode=g.gaussian;
                if (ImGui::Combo("##mode",&mode,"Polygon\0Gaussian\0")) g.gaussian=mode!=0;
                ImGui::TableNextColumn();
                if (ImGui::SmallButton("Focus")) { focus=int(i); reframe=true; }
                ImGui::EndDisabled();
                if (!environment) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Solo")) {
                        models.solo(i);
                        if (g.draws) { focus=int(i); reframe=true; }
                    }
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}
}

void Panel::render(RenderSettings& s, const Stats& stats, const std::vector<SceneCamera>& cameras, bool& reframe) {
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    const auto& io = ImGui::GetIO();
    if (open) {
        ImGui::SetNextWindowPos({io.DisplaySize.x-16, 16}, ImGuiCond_FirstUseEver, {1,0});
        ImGui::SetNextWindowSize({470, 0}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSizeConstraints({430, 80}, {600, std::max(80.f, io.DisplaySize.y-32)});
        if (ImGui::Begin("Scene studio", &open)) {
            ImGui::TextDisabled("F1 Panel   F3 Stats   Esc Cursor");
            ImGui::SeparatorText("View");
            if (ImGui::BeginCombo("Camera", camera < 0 ? "Overview" : cameras[camera].name.c_str())) {
                for (int i = -1; i < int(cameras.size()); ++i) {
                    if (ImGui::Selectable(i < 0 ? "Overview" : cameras[i].name.c_str(), i == camera)) {
                        camera = i;
                        focus = -1;
                        reframe = true;
                    }
                }
                ImGui::EndCombo();
            }
            if (ImGui::Combo("Light", &s.preset, presetNames, IM_ARRAYSIZE(presetNames))) s.light = presets[s.preset];
            ImGui::Combo("Channel", &s.debug, debugNames, IM_ARRAYSIZE(debugNames));
            ImGui::SliderFloat("Exposure", &s.light.exposure, -4, 4, "%.2f EV", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::CollapsingHeader("Scene Objects",ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::BeginDisabled(s.models.beforeSolo.empty());
                if (ImGui::Button("Restore")) s.models.restore();
                ImGui::EndDisabled();
                ImGui::SameLine(); if (ImGui::Button("Reset view")) { focus=-1; reframe=true; }
                ImGui::SameLine(); if (ImGui::Button("Reset Defaults")) {
                    s.models.reset(); focus=-1; reframe=true;
                }
                modelSection(s.models,true,focus,reframe);
                modelSection(s.models,false,focus,reframe);
            }
            if (ImGui::CollapsingHeader("Sun and sky")) {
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
            if (ImGui::CollapsingHeader("Rendering")) {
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
            if (ImGui::CollapsingHeader("Global illumination")) {
                ImGui::Checkbox("Probe GI",&s.probes);
                ImGui::SameLine(); ImGui::Checkbox("Reflections",&s.reflections);
                if (!stats.giAvailable) ImGui::TextDisabled("No probe cache (--gi-cache DIR)");
                else if (!stats.giValid) ImGui::TextDisabled("Scene changed: sky fallback");
                ImGui::Checkbox("Half-resolution SSGI",&s.ssgi);
                ImGui::SliderFloat("GI strength",&s.giStrength,0,2,"%.2f");
            }
            if (ImGui::CollapsingHeader("Gaussian")) {
                ImGui::Combo("Density / LOD",&s.lod,"Auto\0High\0Medium\0Low\0");
                ImGui::SliderFloat("Splat scale",&s.splatScale,.35f,2.f,"%.2f",ImGuiSliderFlags_AlwaysClamp);
                ImGui::Text("%u submitted / %.1f MiB",stats.splats,stats.splatMiB);
                if (ImGui::Button("Coverage / Final")) s.debug=s.debug==11?0:11;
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
            ImGui::Text("Splats %u / %.1f MiB",stats.splats,stats.splatMiB);
            ImGui::Text("Targets %.1f / allocated %.1f MiB",stats.targetMiB,stats.allocationMiB);
            ImGui::Text("Shadow %.2f  GS %.2f  Mesh+blend %.2f",stats.passes[0],stats.passes[1],stats.passes[2]);
            ImGui::Text("Resolve+GI %.2f  Post %.2f",stats.passes[3],stats.passes[4]);
            ImGui::Text("Lights %u   Overflow %u",stats.activeLights,stats.overflow);
            ImGui::Text("Light upload %.2f MiB", stats.uploadBytes/1048576.f);
        }
        ImGui::End();
    }
    ImGui::Render();
}
