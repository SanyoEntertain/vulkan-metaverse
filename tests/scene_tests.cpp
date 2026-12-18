#include "render_settings.hpp"
#include "scene.hpp"

#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
void expect(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

bool near(float a, float b) { return std::abs(a-b) < 1e-4f; }
bool near(Vec3 a, Vec3 b) { return near(a.x,b.x) && near(a.y,b.y) && near(a.z,b.z); }

void testScene(const std::filesystem::path& fixtures) {
    const auto scene = loadScene(fixtures / "sparse-scene.gltf");
    expect(scene.draws.size() == 3 && scene.primitives.size() == 2, "Default scene and shared mesh");
    expect(scene.draws[0].primitive == scene.draws[1].primitive, "Instances must share primitive GPU data");
    expect(near(transformPoint(scene.draws[0].world, {}), {11, 3, 3}), "Nested world transform");
    expect(!scene.draws[0].mirrored && scene.draws[1].mirrored, "Negative scale must flip winding");
    expect(near(scene.bounds.low, {6, 1, 0}) && near(scene.bounds.high, {12, 7, 5}), "Transformed scene bounds");
    expect(scene.vertices.size() == 7 && scene.indices == std::vector<uint32_t>{0,1,2,1,3,2,0,1,2}, "Sparse and implicit indices");
    expect(near(scene.vertices[2].position, {0, 2, 0}) && near(scene.vertices[3].position, {1, 2, 0}), "Tightly packed sparse overrides of interleaved positions");
    expect(near(scene.vertices[4].normal, {0, 0, 1}), "Flat normal for non-indexed mesh");
    expect(near(scene.vertices[0].color.y, 127.0f/255) && near(scene.vertices[1].uv.x, 0.75f), "Normalized colors and transformed TEXCOORD_1");
    expect(scene.primitives[0].material.unlit && scene.primitives[0].material.doubleSided &&
           near(scene.primitives[0].material.baseColor.x, 0.5f) &&
           near(scene.primitives[0].material.alphaCutoff, 0.2f), "Material settings and native MASK cutoff");
    expect(scene.cameras.size() == 1 && scene.cameras[0].name == "Interior" &&
           near(scene.cameras[0].position, {11, 4, 9}) && near(scene.cameras[0].forward, {0, 0, -1}),
           "Transform an imported camera through the node hierarchy");
    expect(scene.textures.size() == 2 && scene.primitives[0].material.texture == 1, "Image and fallback texture slots");
    const auto& texture = scene.textures[1];
    expect(texture.width == 2 && texture.height == 2 && texture.rgba.size() == 16 &&
           texture.rgba[0] == 255 && texture.rgba[1] == 0 && texture.rgba[9] == 0 && texture.rgba[10] == 255,
           "Decode embedded PNG without flipping rows");
    expect(!texture.linearMin && texture.wrapU == Texture::Wrap::clamp, "Sampler settings");

    bool correctlyRejected{};
    try {
        (void)loadScene(fixtures / "unsupported.gltf");
    } catch (const std::runtime_error& error) {
        correctlyRejected = std::string_view(error.what()).find("Unsupported required glTF extension: VENDOR_test_extension") != std::string_view::npos;
    }
    expect(correctlyRejected, "Unsupported required extension should be named");
}

void testComposition(const std::filesystem::path& fixtures) {
    const auto base = fixtures / "sparse-scene.gltf";
    const auto addon = fixtures / "cutout-addon.gltf";
    const auto blended = loadScene(addon);
    expect(blended.primitives.at(0).material.blend && blended.primitives.at(0).material.alphaCutoff < 0,
           "Native BLEND should stay translucent unless cutout was requested");
    const SceneLayer layers[] = {{addon, {0, -2, -1}, true}, {addon, {20, 2, 2}, true}, {base, {30, 0, 0}}};
    const auto scene = loadComposition(base, layers);
    expect(scene.draws.size() == 8 && scene.primitives.size() == 3 && scene.vertices.size() == 10 &&
           scene.indices.size() == 12 && scene.textures.size() == 3, "Repeated assets share geometry and textures");
    const auto& primitive = scene.primitives[2];
    expect(primitive.firstIndex == 9 && primitive.vertexOffset == 7 && primitive.indexCount == 3 &&
           primitive.material.texture == 2 && near(primitive.material.alphaCutoff, 0.5f), "Rebase buffers, texture slots and apply cutout");
    expect(scene.textures[2].rgba[3] == 255 && scene.textures[2].rgba[7] == 0, "Cutout texture keeps its alpha channel");
    expect(scene.draws[3].primitive == 2 && scene.draws[4].primitive == 2 && scene.draws[5].primitive == 0,
           "Instances reuse rebased primitive indices, including the base as an add-on");
    expect(near(transformPoint(scene.draws[3].world, {}), {0, -2, -1}) &&
           near(transformPoint(scene.draws[4].world, {}), {20, 2, 2}) &&
           near(transformPoint(scene.draws[5].world, {}), {41, 3, 3}), "Apply distinct world-space translations");
    expect(near(scene.bounds.low, {0, -2, -1}) && near(scene.bounds.high, {42, 7, 5}), "Composed bounds include translated layers");
    expect(scene.cameras.size() == 1 && scene.cameras[0].name == "Interior", "Only the base scene supplies startup cameras");
    expect(scene.layerNames.size() == 4 && scene.draws[3].layer == 1 && scene.draws[4].layer == 2,
           "Repeated layers share geometry but have independent visibility");
}

void testPlacement(const std::filesystem::path& fixtures) {
    const auto base = fixtures / "sparse-scene.gltf";
    const auto lights = fixtures / "lights.gltf";
    const SceneLayer layers[] = {{base, {30,5,20}, false, 90, 2, true},
                                 {lights, {10,2,3}, false, 90, 2, true}};
    const auto scene = loadComposition(base, layers);
    const auto& draw = scene.draws.at(3);
    expect(draw.primitive == scene.draws.front().primitive && scene.draws.at(4).mirrored,
           "Placement should share the source geometry and keep winding");
    expect(near(transformPoint(draw.world, {}), {31,9,16}) &&
           near(transformPoint(draw.world, {1,0,0}), {31,9,14}), "Ground pivot, yaw and uniform scale");
    expect(near(scene.bounds.low, {6,1,-3}) && near(scene.bounds.high, {35,17,26}), "Placed draws update scene bounds");
    const auto& marker = scene.lights.at(0);
    expect(marker.layer == 2 && near(marker.position, {12,8,5}) && near(marker.direction, {-1,0,0}) &&
           marker.range == 2 && marker.intensity == 4, "Light follows placement without scaling photometric parameters");

    bool invalidScale{};
    try {
        const SceneLayer bad[] = {{base, {}, false, 0, 0, true}};
        (void)loadComposition(base, bad);
    } catch (const std::runtime_error& error) {
        invalidScale = std::string_view(error.what()).find("positive scale") != std::string_view::npos;
    }
    expect(invalidScale, "Reject zero scale even for non-CLI callers");
}

void testPbr(const std::filesystem::path& fixtures) {
    const auto path = fixtures / "pbr.gltf";
    const auto scene = loadScene(path);
    expect(scene.lampAnchors.size() == 1 && near(scene.lampAnchors[0], {2,4,4}), "Lamp marker uses the parent transform");
    const auto& m = scene.primitives.at(0).material;
    expect(near(m.metallic,.15f) && near(m.roughness,.35f) && near(m.normalScale,.7f) &&
           near(m.occlusionStrength,.4f) && near(m.emission,{.25f,.5f,1}), "Read glTF PBR factors");
    expect(scene.textures.size() == 4 && m.texture == m.emissive && m.metalRough == m.occlusion &&
           scene.textures.at(m.normal).role == Texture::Role::normal &&
           scene.textures.at(m.metalRough).role == Texture::Role::data, "Deduplicate maps only within compatible roles");
    const auto& v = scene.vertices.at(1);
    expect(near(v.tangent.w,-1) && near(v.uv.x,1) && near(v.metalUV.x,1.5f), "Preserve tangent sign and per-map UV transforms");
    const SceneLayer layers[] = {{path, {3, 0, 0}}};
    const auto combined = loadComposition(fixtures / "sparse-scene.gltf", layers);
    const auto& copy = combined.primitives.at(2).material;
    expect(copy.texture == m.texture+1 && copy.normal == m.normal+1 && copy.metalRough == m.metalRough+1 &&
           copy.emissive == m.emissive+1 && copy.occlusion == m.occlusion+1, "Rebase every material texture in add-ons");
}

void testRendering() {
    Texture t{2,1,{0,0,0,0,255,255,255,255}};
    prepareTexture(t, 2);
    expect(t.mips.size() == 1 && t.mips[0][0] == 188 && t.mips[0][3] == 128, "Linear-light mip with linear alpha");
    t.role = Texture::Role::data;
    prepareTexture(t, 1);
    expect(t.width == 1 && t.mips.empty() && t.rgba[0] == 128, "Data maps are not sRGB");
    Texture n{3,1,{255,128,128,255,128,255,128,255,128,128,255,255}};
    n.role = Texture::Role::normal;
    prepareTexture(n, 1);
    expect(n.rgba[2] > 195 && n.rgba[0] == n.rgba[2], "Re-normalize non-power-of-two normal mip");
    Bounds b{{-1,-1,-1},{1,1,1}};
    auto m = Mat4::identity();
    expect(inFrustum(m,b), "Bounds intersect frustum");
    m.at(2,3) = -1.1f;
    expect(!inFrustum(m,b), "Vulkan near plane rejects negative depth");
    m.at(2,3) = 2.1f;
    expect(!inFrustum(m,b), "Reject beyond far plane");
    expect(inFrustum(sunMatrix(b,normalized({1,2,3})), b), "Shadow camera contains scene");
}

void testCamera() {
    Bounds bounds;
    bounds.add({-1, -2, -1});
    bounds.add({1, 2, 1});
    Camera camera;
    camera.frame(bounds, 0.5f);
    expect(near(normalized(bounds.center()-camera.position), camera.forward()), "Reframe must aim at scene center");
    const auto projection = perspective(Camera::fovY, 1, 0.1f, 100.0f);
    auto clipZ = [&](float z) { return (projection.at(2, 2)*z + projection.at(2, 3)) / -z; };
    expect(projection.at(1, 1) < 0 && near(clipZ(-0.1f), 0) && near(clipZ(-100), 1), "Vulkan projection conventions");
    const auto start = camera.position;
    const auto dir = camera.forward();
    camera.move(1, 0, 0, 0.25f, false);
    expect(near(camera.position-start, dir * (bounds.radius()*0.2f)), "Forward movement uses pitch and frame time");
    camera.look(350, -10000);
    expect(camera.pitch < 1.57f && camera.forward().y > 0.99f && finite(camera.forward()), "Mouse look and pitch limit");
    camera.startAt(bounds, {"Interior", {1, 3, 2}, {0, 0, -1}, 0.9f, 0.02f, 0.0f});
    expect(near(camera.position, {1, 3, 2}) && near(camera.forward(), {0, 0, -1}) &&
           near(camera.verticalFov, 0.9f) && near(camera.nearPlane, 0.02f) &&
           near(perspective(camera.verticalFov, 1, camera.nearPlane, camera.farPlane).at(2, 2), -1),
           "Use the imported camera with an infinite far plane");
    camera.speed = 3;
    camera.move(0, 0, 1, 0.5f, false);
    expect(near(camera.position, {1, 4.5f, 2}), "Use the requested flight speed");
}
} // namespace

int main(int argc, char** argv) {
    try {
        expect(argc == 2, "Provide the fixtures directory");
        testScene(argv[1]);
        testComposition(argv[1]);
        testPlacement(argv[1]);
        testCamera();
        testPbr(argv[1]);
        testRendering();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
