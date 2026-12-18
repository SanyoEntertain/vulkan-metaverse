#include "lights.hpp"
#include <iostream>
#include <stdexcept>

namespace {
void expect(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void checkFixtures(Scene& scene, size_t count) {
    for (const auto& draw : scene.draws)
        expect(draw.fixture == Draw::Fixture::none, "Fixture overrides must be opt-in");
    const auto lamps = bindSponzaLamps(scene);
    expect(lamps.size() == count, "Lamp count");
    std::vector<int> glass(count), bulbs(count);
    for (const auto& draw : scene.draws) {
        if (draw.fixture == Draw::Fixture::none) continue;
        expect(draw.layer == 0, "No overrides on add-ons");
        const auto index = draw.lampIndex;
        if (draw.fixture == Draw::Fixture::glass) ++glass.at(index);
        else if (draw.fixture == Draw::Fixture::bulb) {
            const auto center = transformPoint(draw.world,scene.primitives.at(draw.primitive).bounds.center());
            expect(length(lamps.at(index)-center)<1e-5f,"Use world-space bulb center");
            ++bulbs.at(index);
        }
    }
    for (size_t i=0; i<count; ++i)
        expect(glass[i]==1 && bulbs[i]==1, "One diffuser and bulb per lamp");
}

void checkLighting(const std::filesystem::path& path) {
    const SceneLayer addon[] = {{path,{0,0,0}}};
    auto scene = loadComposition(path,addon);
    checkFixtures(scene,1);
    expect(length(scene.primitives.at(1).material.emission-Vec3{8,4,2})<1e-5f,"Emissive strength and shared material");
    expect(scene.lights.front().intensity==0,"Original glTF marker unchanged");
    RenderSettings s;
    s.models=registerModels(scene,addon);
    s.lamps = bindSponzaLamps(scene);
    Camera camera;
    LightGrid grid;
    Stats stats;
    auto update = [&] {
        Frame frame(camera,1,scene.bounds,s,false);
        grid.build(frame,s,scene.lights,stats);
        return frame;
    };
    auto day = update();
    expect(day.lampInfo.y==0 && !stats.activeLights,"Daylight turns off lamps");
    s.light = presets[2];
    auto night = update();
    expect(night.horizon.w==1 && night.sky.w<day.sky.w && night.lampInfo.y>0,"Lunar sky and local lighting");
    expect(stats.activeLights==1 && grid.records.at(0).directionOuter.w==-2 && !grid.indices.empty(),"Clustered lamp with stable shadow slot");
    expect(lampTint(2000).z < lampTint(4000).z,"Lamp color temperature");
    s.models.groups[0].shown=false;
    expect(update().lampInfo.y==0 && stats.activeLights==0,"Hide base layer and its lighting together");
}

void checkPunctualLights(const std::filesystem::path& fixture) {
    SceneLayer layers[] = {{fixture,{0,0,-4}}, {fixture,{4,0,-4}}};
    layers[0].tag={"a","Light A",false};
    layers[1].tag={"b","Light B",false};
    const auto scene = loadComposition(fixture,layers);
    expect(scene.lights.size()==9,"Three lights per instance");
    const auto& point = scene.lights.at(3);
    expect(length(point.position-Vec3{-1,0,-3})<.0001f && point.layer==1 && point.range==2 && point.intensity==4,
           "Parent TRS and layer translation must not scale intensity or range");
    const auto& spot = scene.lights.at(4);
    expect(spot.range==0 && spot.direction.z==-1 && std::abs(spot.outerCos-std::cos(.5f))<1e-5f &&
           spot.innerCos>spot.outerCos && scene.lights.at(5).directional,"Spot cone and local -Z");
    RenderSettings settings;
    settings.models=registerModels(scene,layers);
    settings.models.groups[0].shown=settings.models.groups[2].shown=false;
    Camera camera;
    camera.aim({0,0,-1});
    Frame frame(camera,1,scene.bounds,settings,false);
    LightGrid grid;
    Stats stats;
    grid.build(frame,settings,scene.lights,stats);
    expect(stats.activeLights==3 && frame.lampInfo.z==2 && !stats.overflow,"Hidden layers and global prefix");
    const auto cell = (4*LightGrid::ny+13)*LightGrid::nx+24;
    expect(grid.indices.at(cell+1)-grid.indices.at(cell)==1 && grid.indices.at(grid.indices[cell])==2,
           "Point sphere must cover the central tile at depth 3");
    expect(grid.indices.at(LightGrid::cells-1)==grid.indices.at(LightGrid::cells),"Exclude distant slices");
    settings.models.groups[1].shown=false;
    grid.build(frame,settings,scene.lights,stats);
    expect(!stats.activeLights && grid.records.empty() && grid.indices.empty() &&
           frame.lampInfo.z==0 && frame.lampInfo.w==0,"Hiding all layers clears the light grid");
}

void checkCube() {
    const Vec3 origin{2,5,-7};
    const Vec3 rays[] = {{1,-.5f,-.25f},{-1,-.5f,.25f},{.25f,1,.5f},{.25f,-1,-.5f},{.25f,-.5f,1},{-.25f,-.5f,-1}};
    for (unsigned face=0; face<6; ++face) {
        auto m = lampMatrix(origin,face);
        auto clip = transformPoint(m,origin+rays[face]);
        expect(std::abs(clip.x-.25f)<1e-5f && std::abs(clip.y-.5f)<1e-5f,"Atlas face orientation");
        expect(std::abs(transformPoint(m,origin+rays[face]*lampNear).z)<1e-5f &&
               std::abs(transformPoint(m,origin+rays[face]*lampRange).z-lampRange)<1e-5f,"Lamp near/far planes");
    }
}
}

int main(int argc,char** argv) try {
    if (argc<2) throw std::runtime_error("Expected fixture path");
    checkLighting(argv[1]);
    checkPunctualLights(std::filesystem::path(argv[1]).parent_path()/"lights.gltf");
    checkCube();
    if (argc>2) {
        auto base = loadScene(argv[2],false,256);
        checkFixtures(base,22);
    }
    std::cout << "Lighting tests passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
